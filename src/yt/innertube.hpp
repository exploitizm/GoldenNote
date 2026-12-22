// youtube-tv - InnerTube client: browse, search, player.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What is read: the player response's playabilityStatus, videoDetails,
// streamingData and captions; adPlacements, adSlots, playerAds and
// adBreakHeartbeatParams are not parsed. The player gets the stream URLs from
// streamingData: the signed googlevideo.com URLs of the adaptive formats.

#pragma once

#include "yt/types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace yt
{

// Only fixed labels from the parser may reach the playback log.
struct PlayerDiagnostic
{
    const char *status = "none";
    const char *result = "unknown";
    const char *peer_family = "unknown";
    bool account_request = false;
    bool has_visitor = false;
};

class InnerTube
{
  public:
    InnerTube();
    ~InnerTube();
    InnerTube(const InnerTube &) = delete;
    InnerTube &operator=(const InnerTube &) = delete;

    // An OAuth access token (see yt/auth.hpp) enables account pages; empty
    // means anonymous requests.
    void set_access_token(std::string token);
    // The content region ("US", "AU": InnerTube's gl) and restricted mode,
    // sent with every request from now on.
    void set_content(std::string region, bool restricted);
    // One request as the current account would make it, the answer body
    // untouched (diagnosis: the raw shape of a page the app does not read yet).
    bool raw(const char *endpoint, const std::string &extra, std::string *body);
    // An account action (like, subscribe, Watch later): needs the sign-in;
    // true when YouTube accepted it, otherwise `error` says why.
    bool act(const char *endpoint, const std::string &extra, std::string *error);
    bool signed_in() const;

    bool home(FeedPage *page, const std::string &continuation = {});
    // params: one entry of the answer's navigation (FeedNavEntry::params),
    // to list only that channel's uploads.
    bool subscriptions(FeedPage *page, const std::string &continuation = {},
                       const std::string &params = {});
    // Any other page as shelves (FEtopics_music, FElibrary, FEhistory, a
    // playlist "VL..."): its browse id and params, or a continuation.
    bool browse(FeedPage *page, const std::string &browse_id, const std::string &params,
                const std::string &continuation = {});
    bool search(const std::string &query, FeedPage *page, const std::string &continuation = {});
    bool player(const std::string &video_id, VideoInfo *info);
    // Like player(), but keeps every client's answer instead of the first one:
    // a stream URL that one client hands out can be refused by googlevideo
    // (403) while another client's URL for the same video plays. The caller
    // tries them in order. Returns false only when no client answered at all.
    bool player_variants(const std::string &video_id, std::vector<VideoInfo> *out,
                         std::string *error);
    // A slot, not a client name: both TV identities have the same name.
    static int player_client_count();
    bool player_variants(const std::string &video_id, std::vector<VideoInfo> *out,
                         std::string *error, int only_client, const char **name = nullptr,
                         PlayerDiagnostic *diagnostic = nullptr);
    // The watch page: what plays next (the items) and, in page->watch, this
    // account's like / subscribe / Watch later state and the comments token.
    bool related(const std::string &video_id, FeedPage *page);
    // One page of a video's comments: WatchState::comments_token first, then
    // each answer's continuation.
    bool comments(const std::string &token, CommentPage *page);
    // A channel page (browseId "UC..."): header (name, avatar, subscriber
    // line), the channel's tabs and the videos of the tab the response
    // answers with.
    bool channel_page(const std::string &channel_id, ChannelPage *page);
    // Switches to one channel tab (browseId + params from ChannelTab).
    bool channel_tab(const std::string &channel_id, const std::string &params, FeedPage *page);
    // Timeout of one HTTP call, in seconds (default 20). The player path runs
    // a chain of clients, so the caller lowers it to keep the total bounded.
    void set_timeout(long seconds);

    // HTTP status of the last call; 401 means the token has to be refreshed.
    long last_status() const;
    const std::string &last_error() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// JSON parsers over one InnerTube response, exposed for the unit tests.
// Feed pages also collect the channels a search answered with (page->channels,
// from channelRenderer objects: channelId, avatar thumbnail, title, subscriber
// line) next to the videos; the walker skips ad renderers as before.
bool parse_feed_page(std::string_view json, FeedPage *page);
bool parse_video_info(std::string_view json, VideoInfo *info);
// A one-line census of one answer's formats ("24 formats: 12 avc, ...; max
// 1080p, host rr5---sn-x.googlevideo.com"): the per-client log line and the
// no-stream failure text both use it. The plain/ciphered counts and the URL
// host make the kind of URL the answer carries visible in yt.log.
std::string format_summary(const std::vector<Format> &formats);
// One short line naming a format and the kind of URL it carries:
// "itag=137 1080p AVC (ciphered)". The service puts it in front of the ffmpeg
// error text when an open fails, so a 403 names the format and its kind
// instead of the bare demuxer string. nullptr becomes "none".
std::string describe_format(const Format *format);
// The player's signature timestamp (sts): yt-dlp's pattern over the player JS
// ("signatureTimestamp":12345 or "sts":12345), without pulling in <regex>.
// Empty when the snippet carries none. Exposed for the unit tests.
std::string signature_timestamp(std::string_view js);
// The TV player JS of one player build ("32ecd6ef"), and that of the build the
// iframe_api script names; empty when it names none. Exposed for the unit tests.
std::string tv_player_js_url(std::string_view build);
std::string current_player_js_url(std::string_view iframe_api);
// A channel browse answer: header, tabs and the selected tab's videos. Also
// exposed for the unit tests.
bool parse_channel_page(std::string_view json, ChannelPage *page);

// The watch page's state for this account (see WatchState); false when the
// answer carries no like or subscribe button.
bool parse_watch_state(std::string_view json, WatchState *state);
// A "next" continuation answer of the comments section.
bool parse_comments(std::string_view json, CommentPage *page);

// A timedtext answer in json3 (events[].segs[].utf8, tStartMs, dDurationMs);
// the cues in order, empty ones left out.
bool parse_timedtext(std::string_view json, std::vector<Caption> *out);
// A caption track's baseUrl asking for json3.
std::string timedtext_json_url(std::string_view base);

// The search suggestions service: ["query", ["one", "two", ...]] (client=
// firefox), or the same wrapped in a JSONP call with each entry an array
// whose first element is the text (client=youtube). At most `limit` entries.
bool parse_suggestions(std::string_view body, std::vector<std::string> *out, std::size_t limit = 8);
// The Shorts sequence. reel/reel_item_watch (seedless) answers the first
// Short - its video in replacementEndpoint.reelWatchEndpoint, the title,
// channel, avatar and age in the overlay's reelPlayerHeaderRenderer - and
// the sequenceContinuation for what follows; reel/reel_watch_sequence
// answers entries[].command.reelWatchEndpoint.videoId and its next token.
bool parse_reel_item(std::string_view json, FeedItem *first, std::string *sequence);
bool parse_reel_sequence(std::string_view json, std::vector<FeedItem> *items,
                         std::string *continuation);
// The request bodies (the "extra" of InnerTube::raw) for both.
std::string reel_item_extra();
std::string reel_sequence_extra(std::string_view sequence);

// The bodies of the account actions: like/like, like/dislike and
// like/removelike take target_extra; subscription/subscribe and
// subscription/unsubscribe take channels_extra; browse/edit_playlist takes
// watch_later_extra (add or remove the video on Watch later, "WL").
std::string target_extra(std::string_view video_id);
std::string channels_extra(std::string_view channel_id);
std::string watch_later_extra(std::string_view video_id, bool add);

// {"browseId":"..."} for InnerTube::raw.
std::string browse_extra(const char *browse_id);
// The URL that asks for the suggestions of `query`.
std::string suggestions_url(std::string_view query);

} // namespace yt
