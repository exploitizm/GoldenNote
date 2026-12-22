// youtube-tv - InnerTube parsing: the shapes the TV client answers with.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The fixtures are hand-written copies of the fields the client reads
// (tests/fixtures/*.json): the walker has to survive renamed renderers, and
// it must never surface an ad.

#include "yt/codec.hpp"
#include "yt/innertube.hpp"

#include "core/save_file.hpp"
#include "http_stub.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace
{

TEST(InnerTube, FeedSkipsShortsRendererAndReelNavigation)
{
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(R"({"items":[
      {"shortsLockupViewModel":{"videoId":"shortlockup","title":{"simpleText":"Short"}}},
      {"reelShelfRenderer":{"items":[
        {"videoRenderer":{"videoId":"shortinshel","title":{"simpleText":"Reel"}}}]}},
      {"videoRenderer":{"videoId":"shortstile1","title":{"simpleText":"Short tile"},
        "navigationEndpoint":{"reelWatchEndpoint":{"videoId":"shortstile1"}}}},
      {"videoRenderer":{"videoId":"longvideo01","title":{"simpleText":"Video"}}},
      {"continuationCommand":{"token":"next-page"}}]})",
                                    &page));
    ASSERT_EQ(page.items.size(), 1u);
    EXPECT_EQ(page.items.front().video_id, "longvideo01");
    EXPECT_EQ(page.continuation, "next-page");
}

std::string fixture(const char *name)
{
    std::string data;
    const std::string path = std::string(HUI_SOURCE_DIR) + "/tests/fixtures/" + name;
    EXPECT_TRUE(hui::save::read_file(path, &data)) << path;
    return data;
}

TEST(InnerTubePlayer, ClientHeadersAndVisitorIdentityFollowTheRequest)
{
    auto &http = hui::testing::HttpStub::instance();
    http.set_handler(
        [](const yt::http::Request &request)
        {
            if (request.url == "https://www.youtube.com/iframe_api")
                return yt::http::Response{503, {}, {}};
            const bool vision =
                request.body.find("\"clientName\":\"VISIONOS\"") != std::string::npos;
            const bool producer =
                request.body.find("\"clientName\":\"IOS_PRODUCER\"") != std::string::npos;
            const bool tv = request.body.find("\"clientName\":\"TVHTML5\"") != std::string::npos;
            const std::string client_id = vision ? "101" : producer ? "92" : tv ? "7" : "1";
            const auto header = [&request](const std::string &name)
            {
                for (const auto &value : request.headers)
                    if (value.name == name)
                        return value.value;
                return std::string();
            };
            EXPECT_EQ(header("X-YouTube-Client-Name"), client_id);
            EXPECT_NE(request.body.find(header("X-YouTube-Client-Version")), std::string::npos);
            EXPECT_EQ(header("Origin"), "https://www.youtube.com");
            EXPECT_EQ(header("Authorization"), tv ? "Bearer test-token" : "");
            if (!vision)
            {
                EXPECT_EQ(header("X-Goog-Visitor-Id"), "test-visitor");
                EXPECT_NE(request.body.find("\"visitorData\":\"test-visitor\""), std::string::npos);
            }
            // A rejected early client must not suppress the playable fallback.
            if (vision)
                return yt::http::Response{200,
                                          R"({"responseContext":{"visitorData":"test-visitor"},
                "playabilityStatus":{"status":"LOGIN_REQUIRED","reason":"Sign in"}})",
                                          {}};
            if (producer)
                return yt::http::Response{200,
                                          R"({"playabilityStatus":{"status":"OK"},
                "videoDetails":{"videoId":"abcdefghijk"},"streamingData":{"adaptiveFormats":[
                {"itag":137,"mimeType":"video/mp4; codecs=\"avc1.640028\"",
                 "width":1920,"height":1080,"url":"https://example.invalid/video"}]}})",
                                          {}};
            return yt::http::Response{200,
                                      R"({"playabilityStatus":{"status":"UNPLAYABLE",
            "reason":"The page needs to be reloaded."}})",
                                      {}};
        });
    yt::InnerTube tube;
    tube.set_access_token("test-token");
    std::vector<yt::VideoInfo> variants;
    std::string error;
    EXPECT_TRUE(tube.player_variants("abcdefghijk", &variants, &error));
    EXPECT_TRUE(error.empty());
    ASSERT_EQ(variants.size(), 1u);
    EXPECT_EQ(variants.front().client, "IOS_PRODUCER");
    // Five clients, and one player lookup that failed and is not repeated at once.
    EXPECT_EQ(http.exchanges().size(), 6u);
    http.clear();
}

TEST(InnerTubePlayer, FindsTheCurrentPlayerBuild)
{
    EXPECT_EQ(yt::current_player_js_url(
                  R"(var scriptUrl = 'https:\/\/www.youtube.com\/s\/player\/32ecd6ef\/www.js';)"),
              "https://www.youtube.com/s/player/32ecd6ef/tv-player-ias.vflset/tv-player-ias.js");
    EXPECT_EQ(yt::current_player_js_url("/s/player/0123abcd/x.js"),
              "https://www.youtube.com/s/player/0123abcd/tv-player-ias.vflset/tv-player-ias.js");
    EXPECT_EQ(yt::current_player_js_url("player/short/ player/0123abcde/ player"), "");
    EXPECT_EQ(yt::current_player_js_url("player/32ecd6ef"), "");
    EXPECT_EQ(yt::current_player_js_url(""), "");
}

// Since 2026-12 an answer no longer names its player JS: a signed-in TV request
// looks the current one up first, sends its timestamp, and passes it on.
TEST(InnerTubePlayer, SignedInAnswersGetTheCurrentPlayerScript)
{
    const std::string js =
        "https://www.youtube.com/s/player/32ecd6ef/tv-player-ias.vflset/tv-player-ias.js";
    auto &http = hui::testing::HttpStub::instance();
    http.set_handler(
        [&js](const yt::http::Request &request) -> yt::http::Response
        {
            if (request.url == "https://www.youtube.com/iframe_api")
                return {
                    200, R"(var s='https:\/\/www.youtube.com\/s\/player\/32ecd6ef\/w.js';)", {}};
            if (request.url == js)
                return {200, "var a={signatureTimestamp:20802};", {}};
            const bool tv = request.body.find("\"clientName\":\"TVHTML5\"") != std::string::npos;
            if (!tv)
                return {200,
                        R"({"playabilityStatus":{"status":"LOGIN_REQUIRED","reason":"Sign in"}})",
                        {}};
            EXPECT_NE(request.body.find("\"signatureTimestamp\":20802"), std::string::npos);
            return {200,
                    R"({"playabilityStatus":{"status":"OK"},"streamingData":{"adaptiveFormats":[
                {"itag":137,"mimeType":"video/mp4; codecs=\"avc1.640028\"","width":1920,"height":1080,
                 "signatureCipher":"url=https%3A%2F%2Fexample.invalid%2Fv&s=abc&sp=sig"}]}})",
                    {}};
        });
    yt::InnerTube tube;
    std::vector<yt::VideoInfo> variants;
    std::string error;

    // Signed out, the lookup would cost megabytes for nothing.
    EXPECT_FALSE(tube.player_variants("abcdefghijk", &variants, &error, 0));
    EXPECT_EQ(http.exchanges().size(), 1u);

    tube.set_access_token("test-token");
    for (int song = 0; song < 2; ++song)
    {
        ASSERT_TRUE(tube.player_variants("abcdefghijk", &variants, &error)) << error;
        ASSERT_EQ(variants.size(), 2u);
        EXPECT_EQ(variants[0].player_js_url, js);
        EXPECT_EQ(variants[1].player_js_url, js);
    }
    // One lookup and one script download serve both songs.
    EXPECT_EQ(http.exchanges().size(), 1u + 2u + 2u * 5u);
    http.clear();
}

TEST(InnerTubeFeed, ReadsEveryVideoShapeAndSkipsTheAd)
{
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(fixture("feed_home.json"), &page)) << page.error;
    ASSERT_EQ(page.items.size(), 3u);

    EXPECT_EQ(page.items[0].video_id, "FIXTUREVID1");
    EXPECT_EQ(page.items[0].title, "The Paper Lantern");
    EXPECT_EQ(page.items[0].author, "Fixture Films");
    EXPECT_EQ(page.items[0].length_s, 634.0);
    EXPECT_FALSE(page.items[0].live);
    EXPECT_EQ(page.items[0].thumbnail_url, "https://i.ytimg.com/vi/FIXTUREVID1/maxresdefault.jpg");

    EXPECT_EQ(page.items[1].video_id, "LIVE-EXAMPLE1");
    EXPECT_EQ(page.items[1].author, "StudioKanal");
    EXPECT_TRUE(page.items[1].live);
    EXPECT_EQ(page.items[1].title, "Live aus dem Studio");

    // compactVideoRenderer, length in seconds as a string.
    EXPECT_EQ(page.items[2].video_id, "HISTORY-0001");
    EXPECT_EQ(page.items[2].length_s, 1830.0);

    for (const yt::FeedItem &item : page.items)
        EXPECT_EQ(item.video_id.find("AD-VIDEO"), std::string::npos) << "an ad reached the feed";

    EXPECT_EQ(page.continuation, "CBQSC2hvbWUtcGFnZS0x");
}

TEST(InnerTubeFeed, ReadsTvTilesUnderTheirShelfTitles)
{
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(fixture("feed_home_tv_shelves.json"), &page)) << page.error;
    // The channel tile, the ad, the Shorts shelf and the playlist that opens
    // on no video are left out; a video on two shelves is on both.
    ASSERT_EQ(page.items.size(), 4u);

    const yt::FeedItem &video = page.items[0];
    EXPECT_EQ(video.video_id, "tilevideo01");
    EXPECT_EQ(video.title, "A Shed Without Nails");
    EXPECT_EQ(video.author, "Delta Kanal");
    EXPECT_EQ(video.detail, "832K views \xe2\x80\xa2 9 days ago");
    EXPECT_EQ(video.thumbnail_url, "https://i.ytimg.com/vi/tilevideo01/hqdefault.jpg");
    EXPECT_DOUBLE_EQ(video.length_s, 23.0 * 60.0 + 52.0);
    EXPECT_FALSE(video.live);
    EXPECT_TRUE(video.label.empty());
    EXPECT_FLOAT_EQ(video.progress, 0.4f);
    EXPECT_EQ(video.shelf, "Recommended");

    // A mix plays the video it opens on and shows its label on the picture.
    const yt::FeedItem &mix = page.items[1];
    EXPECT_EQ(mix.video_id, "mixvideo001");
    EXPECT_EQ(mix.title, "A mix");
    EXPECT_EQ(mix.author, "Band, Singer, and more");
    EXPECT_EQ(mix.label, "Mix");
    EXPECT_DOUBLE_EQ(mix.length_s, 0.0);
    EXPECT_EQ(mix.shelf, "Recommended");
    // The row's own token sits on the last item the row gave, and only there.
    EXPECT_EQ(mix.row_more, "row-more");
    EXPECT_TRUE(video.row_more.empty());

    // The title in avatarLockup.avatarLockupRenderer, as the TV client sends it.
    const yt::FeedItem &live = page.items[2];
    EXPECT_EQ(live.video_id, "tilelive001");
    EXPECT_TRUE(live.live);
    EXPECT_EQ(live.author, "Some Channel");
    EXPECT_EQ(live.detail, "1.2K watching");
    EXPECT_LT(live.progress, 0.0f);
    EXPECT_EQ(live.shelf, "Live now");

    EXPECT_EQ(page.items[3].video_id, "tilevideo01");
    EXPECT_EQ(page.items[3].shelf, "Live now");

    EXPECT_EQ(page.continuation, "tv-next");
}

TEST(InnerTubeFeed, ReadsTheNextPageOfTvShelves)
{
    // A continuation answer: the shelves under sectionListContinuation, its
    // next token beside them; a row's own token is not the page's.
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(R"({"continuationContents":{"sectionListContinuation":{
      "contents":[{"shelfRenderer":{
        "headerRenderer":{"shelfHeaderRenderer":{"avatarLockup":{"avatarLockupRenderer":
          {"title":{"simpleText":"Gaming"}}}}},
        "content":{"horizontalListRenderer":{
          "items":[{"tileRenderer":{"contentType":"TILE_CONTENT_TYPE_VIDEO",
            "contentId":"gamevideo01",
            "metadata":{"tileMetadataRenderer":{"title":{"simpleText":"A game"}}},
            "onSelectCommand":{"watchEndpoint":{"videoId":"gamevideo01"}}}}],
          "continuations":[{"nextContinuationData":{"continuation":"row-token"}}]}}}}],
      "continuations":[{"nextContinuationData":{"continuation":"page-3"}}]}}})",
                                    &page));
    ASSERT_EQ(page.items.size(), 1u);
    EXPECT_EQ(page.items[0].shelf, "Gaming");
    EXPECT_EQ(page.items[0].row_more, "row-token");
    EXPECT_EQ(page.continuation, "page-3");
}

TEST(InnerTubeFeed, ReadsTheNextTilesOfOneRow)
{
    // The answer to a row token: tiles and the row's next token, no page token.
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(R"({"continuationContents":{"horizontalListContinuation":{
      "items":[
        {"tileRenderer":{"contentType":"TILE_CONTENT_TYPE_VIDEO","contentId":"rowvideo001",
          "metadata":{"tileMetadataRenderer":{"title":{"simpleText":"One"}}},
          "onSelectCommand":{"watchEndpoint":{"videoId":"rowvideo001"}}}},
        {"tileRenderer":{"contentType":"TILE_CONTENT_TYPE_VIDEO","contentId":"rowvideo002",
          "metadata":{"tileMetadataRenderer":{"title":{"simpleText":"Two"}}},
          "onSelectCommand":{"watchEndpoint":{"videoId":"rowvideo002"}}}}],
      "continuations":[{"nextContinuationData":{"continuation":"row-after"}}]}}})",
                                    &page));
    ASSERT_EQ(page.items.size(), 2u);
    EXPECT_TRUE(page.items[0].row_more.empty());
    EXPECT_EQ(page.items[1].row_more, "row-after");
    EXPECT_TRUE(page.continuation.empty());
}

TEST(InnerTubeFeed, ReadsWebShelvesAndTheViewsAndAgeLine)
{
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(R"({"contents":[
      {"videoRenderer":{"videoId":"loosevideo1","title":{"simpleText":"Loose"}}},
      {"richShelfRenderer":{"title":{"runs":[{"text":"Trending"}]},"contents":[
        {"videoRenderer":{"videoId":"webvideo001","title":{"runs":[{"text":"Web"}]},
          "shortViewCountText":{"simpleText":"370K views"},
          "publishedTimeText":{"simpleText":"1 month ago"},
          "thumbnailOverlays":[{"thumbnailOverlayResumePlaybackRenderer":
            {"percentDurationWatched":100}}]}},
        {"shelfRenderer":{"content":{"items":[
          {"videoRenderer":{"videoId":"nestedvid01","title":{"simpleText":"Nested"}}}]}}}]}},
      {"shelfRenderer":{"title":{"simpleText":"Music"},"content":{"items":[
        {"videoRenderer":{"videoId":"musicvideo1","title":{"simpleText":"Song"},
          "viewCountText":{"runs":[{"text":"1,234"},{"text":" views"}]}}}]}}}]})",
                                    &page));
    ASSERT_EQ(page.items.size(), 4u);
    EXPECT_EQ(page.items[0].shelf, "");
    EXPECT_EQ(page.items[0].detail, "");
    EXPECT_EQ(page.items[1].shelf, "Trending");
    EXPECT_EQ(page.items[1].detail, "370K views \xe2\x80\xa2 1 month ago");
    EXPECT_FLOAT_EQ(page.items[1].progress, 1.0f);
    // A shelf without a title keeps the name of the shelf around it.
    EXPECT_EQ(page.items[2].shelf, "Trending");
    EXPECT_EQ(page.items[3].shelf, "Music");
    EXPECT_EQ(page.items[3].detail, "1,234 views");
}

TEST(InnerTubeFeed, ReadsTheSubscriptionsChannelList)
{
    // The TV Subscriptions answer: its secondary navigation lists "All",
    // the channels (avatar, filter params, new-upload style) and the "A-Z"
    // heading; the "All" tab's content is the feed itself.
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(R"({"contents":{"tvBrowseRenderer":{"content":{
      "tvSecondaryNavRenderer":{"sections":[{"tvSecondaryNavSectionRenderer":{"tabs":[
        {"tabRenderer":{"title":"All","selected":true,"icon":{"iconType":"LIST"},
          "endpoint":{"browseEndpoint":{"browseId":"FEsubscriptions"}},
          "content":{"tvSurfaceContentRenderer":{"content":{"sectionListRenderer":{"contents":[
            {"shelfRenderer":{"content":{"horizontalListRenderer":{"items":[
              {"tileRenderer":{"contentType":"TILE_CONTENT_TYPE_VIDEO",
                "metadata":{"tileMetadataRenderer":{"title":{"simpleText":"Upload"}}},
                "onSelectCommand":{"watchEndpoint":{"videoId":"subsvideo01"}}}}]}}}}]}}}}}},
        {"tabRenderer":{"title":"Delta Kanal","presentationStyle":{"style":"NEW_CONTENT"},
          "endpoint":{"browseEndpoint":{"browseId":"FEsubscriptions","params":"delta-params"}},
          "thumbnail":{"thumbnails":[{"url":"//yt3.ggpht.com/delta=s48","width":48},
                                     {"url":"//yt3.ggpht.com/delta=s88","width":88}]}}},
        {"tabRenderer":{"title":"A-Z","unselectable":true}},
        {"tabRenderer":{"title":"Delta Kanal",
          "endpoint":{"browseEndpoint":{"browseId":"FEsubscriptions","params":"delta-params"}}}}
      ]}}]}}}}})",
                                    &page));
    ASSERT_EQ(page.items.size(), 1u);
    EXPECT_EQ(page.items[0].video_id, "subsvideo01");
    ASSERT_EQ(page.nav.size(), 4u);
    EXPECT_EQ(page.nav[0].title, "All");
    EXPECT_TRUE(page.nav[0].params.empty());
    EXPECT_FALSE(page.nav[0].section);
    EXPECT_EQ(page.nav[1].title, "Delta Kanal");
    EXPECT_EQ(page.nav[1].params, "delta-params");
    EXPECT_EQ(page.nav[1].thumbnail_url, "https://yt3.ggpht.com/delta=s88");
    EXPECT_TRUE(page.nav[1].fresh);
    EXPECT_TRUE(page.nav[2].section);
    EXPECT_EQ(page.nav[2].title, "A-Z");
    EXPECT_FALSE(page.nav[3].fresh);
}

TEST(InnerTubeFeed, ReadsTheLibraryCardsAndPlaylistPages)
{
    // The TV Library: an untitled row of coloured cards (wormhole tiles with
    // a gradient and a page to open), then shelves of videos and playlists
    // that open their own page.
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(R"({"contents":{"sectionListRenderer":{"contents":[
      {"shelfRenderer":{"content":{"horizontalListRenderer":{"items":[
        {"tileRenderer":{"style":"TILE_STYLE_YTLR_WORMHOLE_RECTANGULAR",
          "contentType":"TILE_CONTENT_TYPE_CHANNEL","contentId":"FEhistory",
          "header":{"tileHeaderRenderer":{
            "thumbnailOverlays":[{"tileMetadataRenderer":{"title":"History"}}],
            "backgroundGradient":"linear-gradient(270deg, #7B3EDB 0%, #36008C 100%);"}},
          "onSelectCommand":{"browseEndpoint":{"browseId":"FEhistory"}}}},
        {"tileRenderer":{"style":"TILE_STYLE_YTLR_WORMHOLE_RECTANGULAR",
          "contentType":"TILE_CONTENT_TYPE_CHANNEL",
          "header":{"tileHeaderRenderer":{
            "thumbnailOverlays":[{"tileMetadataRenderer":{"title":{"simpleText":"Watch later"}}}],
            "backgroundGradient":"linear-gradient(90deg, #1F5F7A 0%, #4A9FD0 100%);"}},
          "onSelectCommand":{"browseEndpoint":{"browseId":"FEmy_youtube","params":"cAc%3D"}}}}
      ]}}}},
      {"shelfRenderer":{"headerRenderer":{"shelfHeaderRenderer":{"avatarLockup":{
          "avatarLockupRenderer":{"title":{"simpleText":"Playlists"}}}}},
        "content":{"horizontalListRenderer":{"items":[
          {"tileRenderer":{"contentType":"TILE_CONTENT_TYPE_PLAYLIST","contentId":"LL",
            "header":{"tileHeaderRenderer":{
              "thumbnail":{"thumbnails":[{"url":"https://i.ytimg.com/vi/x/hq720.jpg?sqp=1"}]},
              "thumbnailOverlays":[{"thumbnailOverlayTimeStatusRenderer":
                {"text":{"simpleText":"11 videos"},"style":"DEFAULT"}}]}},
            "metadata":{"tileMetadataRenderer":{"title":{"simpleText":"Liked videos"}}},
            "onSelectCommand":{"browseEndpoint":{"browseId":"VLLL"}}}},
          {"tileRenderer":{"contentType":"TILE_CONTENT_TYPE_PLAYLIST",
            "metadata":{"tileMetadataRenderer":{"title":{"simpleText":"music"}}},
            "onSelectCommand":{"browseEndpoint":{"browseId":"VLPLmusic"}}}}
        ]}}}}
    ]}}})",
                                    &page));
    ASSERT_EQ(page.items.size(), 4u);

    const yt::FeedItem &history = page.items[0];
    EXPECT_TRUE(history.card);
    EXPECT_EQ(history.title, "History");
    EXPECT_EQ(history.browse_id, "FEhistory");
    EXPECT_TRUE(history.video_id.empty());
    EXPECT_EQ(history.card_left, 0x36008Cu); // 270deg: the second colour is on the left
    EXPECT_EQ(history.card_right, 0x7B3EDBu);
    EXPECT_EQ(history.shelf, "");

    const yt::FeedItem &later = page.items[1];
    EXPECT_EQ(later.title, "Watch later");
    EXPECT_EQ(later.browse_params, "cAc%3D");
    EXPECT_EQ(later.card_left, 0x1F5F7Au);
    EXPECT_EQ(later.card_right, 0x4A9FD0u);

    const yt::FeedItem &liked = page.items[2];
    EXPECT_FALSE(liked.card);
    EXPECT_EQ(liked.title, "Liked videos");
    EXPECT_EQ(liked.browse_id, "VLLL");
    EXPECT_TRUE(liked.video_id.empty());
    EXPECT_EQ(liked.label, "11 videos");
    EXPECT_EQ(liked.shelf, "Playlists");

    EXPECT_EQ(page.items[3].browse_id, "VLPLmusic");
    EXPECT_EQ(page.items[3].label, "Playlist");
}

TEST(InnerTubeReel, ReadsTheFirstShortAndTheSequence)
{
    yt::FeedItem first;
    std::string sequence;
    ASSERT_TRUE(yt::parse_reel_item(R"({"overlay":{"reelPlayerOverlayRenderer":{
        "reelPlayerHeaderSupportedRenderers":{"reelPlayerHeaderRenderer":{
          "reelTitleText":{"runs":[{"text":"A Short About Nothing"}]},
          "timestampText":{"simpleText":"1 month ago"},
          "channelNavigationEndpoint":{"browseEndpoint":{"browseId":"UCffffffffffffffffffffff"}},
          "channelTitleText":{"runs":[{"text":"@zetakanal"}]},
          "channelThumbnail":{"thumbnails":[{"url":"https://yt3.ggpht.com/a=s88","width":88}]}}}}},
      "status":"REEL_ITEM_WATCH_STATUS_SUCCEEDED",
      "replacementEndpoint":{"reelWatchEndpoint":{"videoId":"SHORTVIDEO1",
        "thumbnail":{"thumbnails":[{"url":"https://i.ytimg.com/vi/SHORTVIDEO1/frame0.jpg",
          "width":1080,"height":1920}]}}},
      "sequenceContinuation":"seq-token"})",
                                    &first, &sequence));
    EXPECT_EQ(first.video_id, "SHORTVIDEO1");
    EXPECT_EQ(first.title, "A Short About Nothing");
    EXPECT_EQ(first.author, "@zetakanal");
    EXPECT_EQ(first.detail, "1 month ago");
    EXPECT_EQ(first.thumbnail_url, "https://i.ytimg.com/vi/SHORTVIDEO1/frame0.jpg");
    EXPECT_EQ(sequence, "seq-token");

    std::vector<yt::FeedItem> items;
    std::string next;
    ASSERT_TRUE(yt::parse_reel_sequence(R"({"entries":[
        {"command":{"reelWatchEndpoint":{"videoId":"SHORTVIDEO2"}}},
        {"command":{"reelWatchEndpoint":{"videoId":"short"}}},
        {"command":{"reelWatchEndpoint":{"videoId":"abcdefghijk"}}}],
      "continuation":"next-token"})",
                                        &items, &next));
    ASSERT_EQ(items.size(), 2u);
    EXPECT_EQ(items[0].video_id, "SHORTVIDEO2");
    EXPECT_EQ(items[1].video_id, "abcdefghijk");
    EXPECT_EQ(next, "next-token");

    EXPECT_FALSE(yt::parse_reel_item("{}", &first, &sequence));
    EXPECT_EQ(yt::reel_sequence_extra("a b"), "\"sequenceParams\":\"a b\"");
}

TEST(InnerTubeFeed, TheRegionAndRestrictedModeGoIntoEveryRequest)
{
    std::string body;
    hui::testing::HttpStub::instance().set_handler(
        [&body](const yt::http::Request &request) -> yt::http::Response
        {
            body = request.body;
            return yt::http::Response{200, R"({"contents":[]})", {}};
        });
    yt::InnerTube tube;
    yt::FeedPage page;
    tube.home(&page);
    EXPECT_NE(body.find("\"gl\":\"US\""), std::string::npos);
    EXPECT_NE(body.find("\"racyCheckOk\":true"), std::string::npos);
    EXPECT_EQ(body.find("enableSafetyMode"), std::string::npos);

    tube.set_content("AU", true);
    tube.home(&page);
    EXPECT_NE(body.find("\"gl\":\"AU\""), std::string::npos);
    EXPECT_NE(body.find("\"user\":{\"enableSafetyMode\":true}"), std::string::npos);
    EXPECT_NE(body.find("\"racyCheckOk\":false"), std::string::npos);
    EXPECT_NE(body.find("\"contentCheckOk\":false"), std::string::npos);

    tube.set_content("not-a-code", false); // anything but a two-letter code is US
    tube.home(&page);
    EXPECT_NE(body.find("\"gl\":\"US\""), std::string::npos);
    hui::testing::HttpStub::instance().clear();
}

TEST(InnerTubePlayer, ReadsTheAudioTrackOfEachStream)
{
    yt::VideoInfo info;
    ASSERT_TRUE(yt::parse_video_info(R"({"playabilityStatus":{"status":"OK"},
      "videoDetails":{"videoId":"dubbedvideo","title":"Dubbed"},
      "streamingData":{"adaptiveFormats":[
        {"itag":251,"url":"https://r.googlevideo.com/a?id=1","mimeType":"audio/webm; codecs=\"opus\"",
         "bitrate":140000,"audioSampleRate":"48000",
         "audioTrack":{"displayName":"Spanish","id":"es.3","audioIsDefault":false}},
        {"itag":251,"url":"https://r.googlevideo.com/a?id=2","mimeType":"audio/webm; codecs=\"opus\"",
         "bitrate":130000,"audioSampleRate":"48000","isDrc":true,
         "audioTrack":{"displayName":"English original","id":"en.4","audioIsDefault":true}}]}})",
                                     &info))
        << info.error;
    ASSERT_EQ(info.formats.size(), 2u);
    EXPECT_EQ(info.formats[0].audio_track, "es.3");
    EXPECT_FALSE(info.formats[0].audio_default);
    EXPECT_FALSE(info.formats[0].audio_drc);
    EXPECT_EQ(info.formats[1].audio_track, "en.4");
    EXPECT_EQ(info.formats[1].audio_track_name, "English original");
    EXPECT_TRUE(info.formats[1].audio_default);
    EXPECT_TRUE(info.formats[1].audio_drc);
}

TEST(InnerTubePlayer, ReadsTheDescriptionChannelViewsAndDate)
{
    yt::VideoInfo info;
    ASSERT_TRUE(yt::parse_video_info(R"({"playabilityStatus":{"status":"OK"},
      "videoDetails":{"videoId":"FIXTUREVID2","title":"Song of the Fixture",
        "author":"Alpha Kanal","channelId":"UCaaaaaaaaaaaaaaaaaaaaaa",
        "shortDescription":"Official video.\nListen now","viewCount":"1234567890",
        "lengthSeconds":"218"},
      "microformat":{"playerMicroformatRenderer":{"publishDate":"2015-01-02"}},
      "streamingData":{"adaptiveFormats":[
        {"itag":251,"url":"https://r.googlevideo.com/a?id=1",
         "mimeType":"audio/webm; codecs=\"opus\"","bitrate":140000}]}})",
                                     &info))
        << info.error;
    EXPECT_EQ(info.channel_id, "UCaaaaaaaaaaaaaaaaaaaaaa");
    EXPECT_EQ(info.description, "Official video.\nListen now");
    EXPECT_EQ(info.view_count, 1234567890LL);
    EXPECT_EQ(info.publish_date, "2015-01-02");
}

TEST(InnerTubeAccount, TheActionBodies)
{
    EXPECT_EQ(yt::target_extra("FIXTUREVID2"), "\"target\":{\"videoId\":\"FIXTUREVID2\"}");
    EXPECT_EQ(yt::channels_extra("UCaaaaa"), "\"channelIds\":[\"UCaaaaa\"]");
    EXPECT_EQ(yt::watch_later_extra("FIXTUREVID2", true),
              "\"playlistId\":\"WL\",\"actions\":[{\"addedVideoId\":\"FIXTUREVID2\","
              "\"action\":\"ACTION_ADD_VIDEO\"}]");
    EXPECT_EQ(yt::watch_later_extra("FIXTUREVID2", false),
              "\"playlistId\":\"WL\",\"actions\":[{\"removedVideoId\":\"FIXTUREVID2\","
              "\"action\":\"ACTION_REMOVE_VIDEO_BY_VIDEO_ID\"}]");

    // Without the sign-in nothing is sent.
    yt::InnerTube tube;
    std::string error;
    EXPECT_FALSE(tube.act("like/like", yt::target_extra("x"), &error));
    EXPECT_EQ(error, "Sign in first");
}

TEST(InnerTubeSuggest, ReadsBothAnswerShapes)
{
    std::vector<std::string> out;
    ASSERT_TRUE(yt::parse_suggestions(R"(["jeff",["jeff arcuri","jeff wittek",7,""]])", &out));
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0], "jeff arcuri");
    EXPECT_EQ(out[1], "jeff wittek");

    // client=youtube: JSONP, each entry an array with the text first.
    ASSERT_TRUE(yt::parse_suggestions(
        R"(window.google.ac.h(["jeff",[["jeff arcuri",0,[512]],["jeff dunham",0]],{"k":1}]))",
        &out));
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[1], "jeff dunham");

    ASSERT_TRUE(yt::parse_suggestions(R"(["a",["1","2","3","4"]])", &out, 3));
    EXPECT_EQ(out.size(), 3u);

    EXPECT_FALSE(yt::parse_suggestions("not json", &out));
    EXPECT_TRUE(out.empty());
}

TEST(InnerTubeSuggest, TheUrlEscapesTheQuery)
{
    EXPECT_EQ(yt::suggestions_url("jeff arcuri & co"),
              "https://suggestqueries.google.com/complete/search?client=firefox&ds=yt&q="
              "jeff%20arcuri%20%26%20co");
}

TEST(InnerTubeFeed, ReadsSearchChannelsAndKeepsThemListsApart)
{
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(fixture("feed_search_channels.json"), &page)) << page.error;

    // Only the two videos: the ad subtree never reaches either list, and a
    // channel renderer never becomes a video.
    ASSERT_EQ(page.items.size(), 2u);
    EXPECT_EQ(page.items[0].video_id, "SEARCH-VID-01");
    EXPECT_EQ(page.items[0].title, "Kanalvideo Eins");
    EXPECT_EQ(page.items[1].video_id, "SEARCH-VID-02");
    EXPECT_EQ(page.items[1].title, "Kanalvideo Zwei");
    for (const yt::FeedItem &item : page.items)
        EXPECT_EQ(item.video_id.find("SEARCH-VID"), 0u) << "only videos belong in items";

    // Three unique channels in encounter order; the repeat of the first
    // channelId collapses.
    ASSERT_EQ(page.channels.size(), 3u);
    EXPECT_EQ(page.channels[0].channel_id, "UCaaaaaaaaaaaaaaaaaaaaaa");
    EXPECT_EQ(page.channels[1].channel_id, "UCbbbbbbbbbbbbbbbbbbbbbb");
    EXPECT_EQ(page.channels[2].channel_id, "UCcccccccccccccccccccccc");

    // videoCountText.simpleText, and the widest of the two thumbnails.
    EXPECT_EQ(page.channels[0].name, "Alpha Kanal");
    EXPECT_EQ(page.channels[0].subscribers, "1.2M subscribers");
    EXPECT_EQ(page.channels[0].thumbnail_url, "https://yt3.ggpht.com/alpha-hq.jpg");

    // title.runs[0].text and subscriberCountText.simpleText.
    EXPECT_EQ(page.channels[1].name, "Beta Kanal");
    EXPECT_EQ(page.channels[1].subscribers, "45K subscribers");
    EXPECT_EQ(page.channels[1].thumbnail_url, "https://yt3.ggpht.com/beta.jpg");

    // subscriberCountText.runs[0].text.
    EXPECT_EQ(page.channels[2].name, "Gamma Kanal");
    EXPECT_EQ(page.channels[2].subscribers, "999 subscribers");
    EXPECT_EQ(page.channels[2].thumbnail_url, "https://yt3.ggpht.com/gamma.jpg");

    EXPECT_EQ(page.continuation, "CBQSCHNlYXJjaC1jaGFubmVscy0x");
}

TEST(InnerTubeFeed, ReadsTvSearchChannelLockupsAndKeepsThemListsApart)
{
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(fixture("feed_search_channels_tv.json"), &page)) << page.error;

    // The video lockup fills the grid; the channel lockup must not leak into
    // it, exactly like a channelRenderer.
    ASSERT_EQ(page.items.size(), 1u);
    EXPECT_EQ(page.items[0].video_id, "TVVID000001");
    EXPECT_EQ(page.items[0].title, "TV Video Eins");
    EXPECT_EQ(page.items[0].author, "Alpha Kanal");
    EXPECT_EQ(page.items[0].length_s, 581.0);
    for (const yt::FeedItem &item : page.items)
        EXPECT_EQ(item.video_id.find("UCeeeeeeeeeeeeeeeeeeeeee"), std::string::npos)
            << "a channel lockup reached the video grid";

    // The channel lockup takes the channelRenderer slot.
    ASSERT_EQ(page.channels.size(), 1u);
    EXPECT_EQ(page.channels[0].channel_id, "UCeeeeeeeeeeeeeeeeeeeeee");
    EXPECT_EQ(page.channels[0].name, "Epsilon Kanal");
    EXPECT_EQ(page.channels[0].subscribers, "565K subscribers");
    EXPECT_EQ(page.channels[0].thumbnail_url,
              "https://yt3.ggpht.com/epsilon=s176-c-k-c0x00ffffff-no-rj-mo");
}

TEST(InnerTubeFeed, GarbageIsAnErrorAndAnEmptyListIsNot)
{
    yt::FeedPage page;
    EXPECT_FALSE(yt::parse_feed_page("not json at all", &page));
    EXPECT_FALSE(page.error.empty());

    page = yt::FeedPage{};
    EXPECT_TRUE(yt::parse_feed_page("{}", &page));
    EXPECT_TRUE(page.items.empty());
    EXPECT_TRUE(page.error.empty());
}

TEST(InnerTubePlayer, ReadsTheAdaptiveFormatsAndTheirCodecs)
{
    yt::VideoInfo info;
    ASSERT_TRUE(yt::parse_video_info(fixture("player_ok.json"), &info)) << info.error;
    EXPECT_EQ(info.video_id, "FIXTUREVID1");
    EXPECT_EQ(info.title, "The Paper Lantern");
    EXPECT_EQ(info.author, "Fixture Films");
    EXPECT_EQ(info.length_s, 634.0);
    EXPECT_FALSE(info.live);
    ASSERT_EQ(info.formats.size(), 5u);

    EXPECT_EQ(info.formats[0].codec, yt::Codec::avc);
    EXPECT_EQ(info.formats[0].itag, 137);
    EXPECT_EQ(info.formats[0].height, 1080);
    EXPECT_EQ(info.formats[1].codec, yt::Codec::vp9);
    EXPECT_EQ(info.formats[2].codec, yt::Codec::av1);
    EXPECT_EQ(info.formats[2].height, 1080);
    EXPECT_EQ(info.formats[3].codec, yt::Codec::opus);
    EXPECT_EQ(info.formats[3].sample_rate, 48000);
    EXPECT_EQ(info.formats[4].codec, yt::Codec::aac);
    EXPECT_EQ(info.formats[4].sample_rate, 44100);

    // The stream selection then picks a codec the settings allow. This answer
    // is 1080p throughout, where only AVC is inside its software-decode ceiling
    // (VP9 stops at 720p, AV1 at 480p), so the AVC entry wins.
    yt::CodecChoice choice;
    const yt::Format *picked = yt::select_video_format(info.formats, choice);
    ASSERT_NE(picked, nullptr);
    EXPECT_EQ(picked->codec, yt::Codec::avc);
    EXPECT_EQ(picked->itag, 137);
    const yt::Format *sound = yt::select_audio_format(info.formats);
    ASSERT_NE(sound, nullptr);
    EXPECT_EQ(sound->codec, yt::Codec::opus);
}

TEST(InnerTubePlayer, ARefusedPlaybackBecomesAnError)
{
    yt::VideoInfo info;
    EXPECT_FALSE(yt::parse_video_info(
        R"({"playabilityStatus":{"status":"UNPLAYABLE","reason":"Video unavailable"}})", &info));
    EXPECT_NE(info.error.find("Video unavailable"), std::string::npos) << info.error;
}

TEST(InnerTubePlayer, ASabrOnlyAnswerIsNamedAndKeptRaw)
{
    // The SABR-only shape (yt-dlp issue #12482): an OK status and a
    // serverAbrStreamingUrl, adaptive entries with DRM metadata but no url and
    // no cipher. Nothing is playable, and the answer must say why.
    const std::string body = fixture("player_sabr.json");
    yt::VideoInfo info;
    ASSERT_TRUE(yt::parse_video_info(body, &info)) << info.error;
    EXPECT_EQ(info.video_id, "SABR-ONLY-01");
    EXPECT_TRUE(info.formats.empty());
    EXPECT_TRUE(info.sabr_only);
    EXPECT_EQ(info.census, "3 adaptive, 0 with url, 0 with cipher, 3 drm, sabr-url present");
    // The untouched body is kept verbatim so the failure can be reproduced.
    EXPECT_EQ(info.raw_body, body);
}

TEST(InnerTubePlayer, AUsableAnswerIsNotSabrOnlyAndKeepsNoRawBody)
{
    yt::VideoInfo info;
    ASSERT_TRUE(yt::parse_video_info(fixture("player_ok.json"), &info)) << info.error;
    ASSERT_EQ(info.formats.size(), 5u);
    EXPECT_FALSE(info.sabr_only);
    EXPECT_EQ(info.census, "5 adaptive, 5 with url, 0 with cipher, 0 drm, sabr-url absent");
    EXPECT_TRUE(info.raw_body.empty());
}

TEST(InnerTubePlayer, ReadsTheSignatureTimestampFromPlayerJs)
{
    // yt-dlp's `(?:signatureTimestamp|sts)\s*:\s*([0-9]{5})` over a snippet.
    EXPECT_EQ(yt::signature_timestamp("var a={signatureTimestamp:20732};"), "20732");
    EXPECT_EQ(yt::signature_timestamp("x.sts : 12345,"), "12345");
    EXPECT_EQ(yt::signature_timestamp("\"signatureTimestamp\":20732"), "20732");
    // Unanchored like the regex: a longer digit run still yields five digits.
    EXPECT_EQ(yt::signature_timestamp("signatureTimestamp:123456"), "12345");
    EXPECT_EQ(yt::signature_timestamp("no timestamp here"), "");
    EXPECT_EQ(yt::signature_timestamp(""), "");
}

TEST(InnerTubeChannel, ReadsTheTabsTheHeaderAndTheSelectedTabItems)
{
    yt::ChannelPage page;
    ASSERT_TRUE(yt::parse_channel_page(fixture("channel_page.json"), &page)) << page.error;

    // Home, Videos and Live, in encounter order; only Home says it is selected.
    ASSERT_EQ(page.tabs.size(), 3u);
    EXPECT_EQ(page.tabs[0].title, "Home");
    EXPECT_EQ(page.tabs[0].params, "EgZob21l");
    EXPECT_TRUE(page.tabs[0].selected);
    EXPECT_EQ(page.tabs[1].title, "Videos");
    EXPECT_EQ(page.tabs[1].params, "EgZ2aWRlb3M");
    EXPECT_FALSE(page.tabs[1].selected);
    EXPECT_EQ(page.tabs[2].title, "Live");
    EXPECT_EQ(page.tabs[2].params, "EglsaXZlc3RyZWFt");
    EXPECT_FALSE(page.tabs[2].selected);

    // The name comes from pageHeaderViewModel.title.dynamicTextViewModel, the
    // avatar is the widest thumbnail, the subscriber line lives in the
    // metadata rows.
    EXPECT_EQ(page.channel.name, "Alpha Kanal");
    EXPECT_EQ(page.channel.thumbnail_url, "https://yt3.ggpht.com/alpha-hq.jpg");
    EXPECT_EQ(page.channel.subscribers, "1.2M subscribers");

    // The same response already carries the selected tab's videos.
    ASSERT_EQ(page.items.size(), 2u);
    EXPECT_EQ(page.items[0].video_id, "CHAN-VID-01");
    EXPECT_EQ(page.items[0].title, "Kanalvideo Eins");
    EXPECT_EQ(page.items[0].length_s, 754.0);
    EXPECT_EQ(page.items[1].video_id, "CHAN-VID-02");
    EXPECT_EQ(page.items[1].title, "Kanalvideo Zwei");
}

TEST(InnerTubeChannel, AFirstTabWithoutASelectedFlagBecomesSelected)
{
    yt::ChannelPage page;
    const std::string json =
        R"({"contents":{"tabs":[{"tabRenderer":{"title":{"simpleText":"Home"}}},)"
        R"({"tabRenderer":{"title":{"simpleText":"Videos"},"selected":true}}]}})";
    ASSERT_TRUE(yt::parse_channel_page(json, &page)) << page.error;
    ASSERT_EQ(page.tabs.size(), 2u);
    EXPECT_FALSE(page.tabs[0].selected);
    EXPECT_TRUE(page.tabs[1].selected);

    yt::ChannelPage other;
    const std::string none =
        R"({"contents":{"tabs":[{"tabRenderer":{"title":{"simpleText":"Home"}}},)"
        R"({"tabRenderer":{"title":{"simpleText":"Videos"}}}]}})";
    ASSERT_TRUE(yt::parse_channel_page(none, &other)) << other.error;
    ASSERT_EQ(other.tabs.size(), 2u);
    EXPECT_TRUE(other.tabs[0].selected) << "the first tab is the fallback";
    EXPECT_FALSE(other.tabs[1].selected);
}

TEST(InnerTubeFeed, ProtocolRelativeThumbnailsGetAScheme)
{
    // Search channel avatars arrive protocol-relative ("//yt3.ggpht.com/..."),
    // which libcurl cannot open, so the parser hands every media URL out
    // through absolute_url().
    yt::FeedPage page;
    ASSERT_TRUE(yt::parse_feed_page(fixture("player_variants.json"), &page)) << page.error;

    ASSERT_EQ(page.channels.size(), 1u);
    EXPECT_EQ(page.channels[0].thumbnail_url, "https://yt3.ggpht.com/proto-hq.jpg");

    // A classic videoRenderer thumbnail and a lockupViewModel image.sources
    // both leave with a scheme too.
    ASSERT_EQ(page.items.size(), 2u);
    EXPECT_EQ(page.items[0].thumbnail_url, "https://i.ytimg.com/vi/PROTO-VID-01/hqdefault.jpg");
    EXPECT_EQ(page.items[1].video_id, "PROTO-LOCK1");
    EXPECT_EQ(page.items[1].thumbnail_url, "https://i.ytimg.com/vi/PROTO-LOCK1/hqdefault.jpg");
}

TEST(InnerTubeChannel, HeaderAvatarFallsBackThroughThreeShapes)
{
    // The decorated avatar is the only shape on the page; its protocol-relative
    // URL still leaves through absolute_url().
    yt::ChannelPage decorated;
    const std::string with_decorated =
        R"({"pageHeaderViewModel":{"title":{"simpleText":"Alpha Kanal"},"image":)"
        R"({"decoratedAvatarViewModel":{"avatar":{"avatarViewModel":{"image":{"sources":)"
        R"([{"url":"//yt3.ggpht.com/deco.jpg","width":176}]}}}}}}})";
    ASSERT_TRUE(yt::parse_channel_page(with_decorated, &decorated)) << decorated.error;
    EXPECT_EQ(decorated.channel.thumbnail_url, "https://yt3.ggpht.com/deco.jpg");

    // Both shapes are present but the channelMetadataRenderer avatar publishes
    // the larger width, so it wins over the decorated avatar.
    yt::ChannelPage metadata;
    const std::string with_metadata =
        R"({"pageHeaderViewModel":{"title":{"simpleText":"Beta Kanal"},"image":)"
        R"({"decoratedAvatarViewModel":{"avatar":{"avatarViewModel":{"image":{"sources":)"
        R"([{"url":"//yt3.ggpht.com/deco-small.jpg","width":72}]}}}}}},)"
        R"("channelMetadataRenderer":{"title":"Beta Kanal","avatar":{"thumbnails":)"
        R"([{"url":"//yt3.ggpht.com/meta-large.jpg","width":900}]}}})";
    ASSERT_TRUE(yt::parse_channel_page(with_metadata, &metadata)) << metadata.error;
    EXPECT_EQ(metadata.channel.thumbnail_url, "https://yt3.ggpht.com/meta-large.jpg");

    // On equal widths the first shape encountered wins, the decorated avatar.
    yt::ChannelPage tie;
    const std::string with_tie =
        R"({"pageHeaderViewModel":{"title":{"simpleText":"Gamma Kanal"},"image":)"
        R"({"decoratedAvatarViewModel":{"avatar":{"avatarViewModel":{"image":{"sources":)"
        R"([{"url":"//yt3.ggpht.com/deco.jpg","width":176}]}}}}}},)"
        R"("channelMetadataRenderer":{"title":"Gamma Kanal","avatar":{"thumbnails":)"
        R"([{"url":"//yt3.ggpht.com/meta.jpg","width":176}]}}})";
    ASSERT_TRUE(yt::parse_channel_page(with_tie, &tie)) << tie.error;
    EXPECT_EQ(tie.channel.thumbnail_url, "https://yt3.ggpht.com/deco.jpg");
}

} // namespace

// The watch page's own state, cut down from a live TVHTML5 "next" answer.
TEST(InnerTubeWatch, TheAccountsStateAndTheCommentsToken)
{
    const std::string json = R"({
      "engagementPanels":[
        {"engagementPanelSectionListRenderer":{"panelIdentifier":"comment-item-section",
          "header":{"engagementPanelTitleHeaderRenderer":{"title":{"runs":[{"text":"Comments"}]},
            "contextualInfo":{"runs":[{"text":"477"}]}}},
          "content":{"sectionListRenderer":{"contents":[{"itemSectionRenderer":{
            "continuations":[{"reloadContinuationData":{"continuation":"first-comments"}}]}}]}}}},
        {"engagementPanelSectionListRenderer":{"panelIdentifier":"video-description-ep-identifier",
          "content":{"subscribeButtonRenderer":{"subscribed":false}}}}],
      "transportControls":{"transportControlsRenderer":{"buttons":[
        {"type":"TRANSPORT_CONTROLS_BUTTON_TYPE_SUBSCRIBE",
         "button":{"subscribeButtonRenderer":{"subscribed":true,"channelId":"UCbbbb"}}},
        {"type":"TRANSPORT_CONTROLS_BUTTON_TYPE_CHANNEL_BUTTON",
         "button":{"videoOwnerRenderer":{"thumbnail":{"thumbnails":[
           {"url":"https://yt3.ggpht.com/a=s48","width":48},{"url":"https://yt3.ggpht.com/a=s88","width":88}]}}}},
        {"type":"TRANSPORT_CONTROLS_BUTTON_TYPE_LIKE_BUTTON",
         "button":{"likeButtonRenderer":{"likeStatus":"DISLIKE"}}},
        {"type":"TRANSPORT_CONTROLS_BUTTON_TYPE_ADD_TO_PLAYLIST",
         "button":{"buttonRenderer":{"icon":{"iconType":"BOOKMARK"}}}}]}}
    })";
    yt::WatchState state;
    ASSERT_TRUE(yt::parse_watch_state(json, &state));
    EXPECT_TRUE(state.known);
    EXPECT_FALSE(state.liked);
    EXPECT_TRUE(state.disliked);
    EXPECT_TRUE(state.subscribed); // the transport's button, not the description's copy
    EXPECT_TRUE(state.saved);
    EXPECT_EQ(state.avatar_url, "https://yt3.ggpht.com/a=s88");
    EXPECT_EQ(state.comments_token, "first-comments");
    EXPECT_EQ(state.comments_count, "477");

    yt::WatchState none;
    EXPECT_FALSE(yt::parse_watch_state(R"({"contents":{}})", &none));
    EXPECT_TRUE(none.comments_token.empty());
}

TEST(InnerTubeWatch, ACommentsPage)
{
    const std::string json = R"({"continuationContents":{"itemSectionContinuation":{
      "contents":[
        {"commentThreadRenderer":{"comment":{"commentRenderer":{
          "authorText":{"simpleText":"@author"},
          "authorThumbnail":{"thumbnails":[{"url":"https://yt3.ggpht.com/b=s48","width":48}]},
          "contentText":{"runs":[{"text":"Sing "},{"text":"for free"}]},
          "publishedTimeText":{"simpleText":"1 day ago"},
          "voteCount":{"simpleText":"15"},
          "pinnedCommentBadge":{"pinnedCommentBadgeRenderer":{}}}}}},
        {"commentThreadRenderer":{"comment":{"commentRenderer":{
          "authorText":{"simpleText":"@viewer"},
          "contentText":{"runs":[{"text":"Nice."}]},
          "publishedTimeText":{"simpleText":"6 years ago"},
          "replyCount":728}}}},
        {"continuationItemRenderer":{}}],
      "continuations":[{"nextContinuationData":{"continuation":"more-comments"}}]}}})";
    yt::CommentPage page;
    ASSERT_TRUE(yt::parse_comments(json, &page));
    ASSERT_EQ(page.items.size(), 2u);
    EXPECT_EQ(page.items[0].author, "@author");
    EXPECT_EQ(page.items[0].text, "Sing for free");
    EXPECT_EQ(page.items[0].age, "1 day ago");
    EXPECT_EQ(page.items[0].likes, "15");
    EXPECT_TRUE(page.items[0].replies.empty());
    EXPECT_TRUE(page.items[0].pinned);
    EXPECT_EQ(page.items[0].avatar_url, "https://yt3.ggpht.com/b=s48");
    EXPECT_EQ(page.items[1].replies, "728");
    EXPECT_TRUE(page.items[1].likes.empty());
    EXPECT_FALSE(page.items[1].pinned);
    EXPECT_EQ(page.continuation, "more-comments");

    yt::CommentPage bad;
    EXPECT_FALSE(yt::parse_comments(R"({"contents":{}})", &bad));
    EXPECT_FALSE(bad.error.empty());
}

TEST(InnerTubeCaptions, TracksCuesAndTheJsonUrl)
{
    const std::string player =
        R"J({"playabilityStatus":{"status":"OK"},"captions":{"playerCaptionsTracklistRenderer":{"captionTracks":[
      {"baseUrl":"https://www.youtube.com/api/timedtext?v=abc&lang=en","name":{"simpleText":"English"},
       "languageCode":"en"},
      {"baseUrl":"/api/timedtext?v=abc&lang=en&kind=asr","name":{"runs":[{"text":"English (auto-generated)"}]},
       "languageCode":"en","kind":"asr"},
      {"name":{"simpleText":"No URL"},"languageCode":"de"}]}}})J";
    yt::VideoInfo info;
    parse_video_info(player, &info);
    ASSERT_EQ(info.captions.size(), 2u);
    EXPECT_EQ(info.captions[0].name, "English");
    EXPECT_FALSE(info.captions[0].automatic);
    EXPECT_EQ(info.captions[1].url, "https://www.youtube.com/api/timedtext?v=abc&lang=en&kind=asr");
    EXPECT_TRUE(info.captions[1].automatic);

    EXPECT_EQ(yt::timedtext_json_url("https://x/api/timedtext?v=a&fmt=srv3&lang=en"),
              "https://x/api/timedtext?v=a&lang=en&fmt=json3");
    EXPECT_EQ(yt::timedtext_json_url("https://x/api/timedtext?v=a&lang=en&fmt=vtt"),
              "https://x/api/timedtext?v=a&lang=en&fmt=json3");
    EXPECT_EQ(yt::timedtext_json_url("https://x/t"), "https://x/t?fmt=json3");

    const std::string json3 = R"({"events":[
      {"tStartMs":0,"dDurationMs":5000,"id":1},
      {"tStartMs":1200,"dDurationMs":2300,"segs":[{"utf8":"Hello "},{"utf8":"there"}]},
      {"tStartMs":3500,"dDurationMs":10,"segs":[{"utf8":"\n"}]},
      {"tStartMs":3600,"dDurationMs":1400,"segs":[{"utf8":"Line one\nline two"}]}]})";
    std::vector<yt::Caption> cues;
    ASSERT_TRUE(yt::parse_timedtext(json3, &cues));
    ASSERT_EQ(cues.size(), 2u);
    EXPECT_EQ(cues[0].text, "Hello there");
    EXPECT_DOUBLE_EQ(cues[0].start_s, 1.2);
    EXPECT_DOUBLE_EQ(cues[0].end_s, 3.5);
    EXPECT_EQ(cues[1].text, "Line one\nline two");
    EXPECT_FALSE(yt::parse_timedtext("{}", &cues));
}
