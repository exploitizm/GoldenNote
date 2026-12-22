// youtube-tv - InnerTube client: browse, search, player.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What is read: browse and search responses are walked for video renderers,
// and ad renderer subtrees (adSlotRenderer, adVideoRenderer, ...) are skipped.
// The player response is read for playabilityStatus, videoDetails,
// streamingData and captions; adPlacements, adSlots, playerAds and
// adBreakHeartbeatParams are not read. The player gets the stream URLs from
// streamingData and nothing else.
//
// YouTube renames response shapes without notice, so the feed parser is a
// tolerant walker over the whole tree (any object with a string videoId and a
// title is an item) rather than a fixed path. Both parsers are the seam the
// unit tests use.

#include "yt/innertube.hpp"

#include "yt/http.hpp"
#include "yt/log.hpp"

#include "third_party/yyjson/yyjson.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace yt
{

namespace
{

// ---- protocol constants ---------------------------------------------------------------------

constexpr const char *kBaseUrl = "https://www.youtube.com/youtubei/v1/";
// A small script that names the player build YouTube serves right now.
constexpr const char *kIframeApiUrl = "https://www.youtube.com/iframe_api";
// A build is replaced every few days, and a failed lookup must not repeat for every song.
constexpr std::chrono::hours kPlayerLifetime{6};
constexpr std::chrono::seconds kPlayerRetry{30};
constexpr const char *kApiKey = "?key=AIzaSyAO_FJ2SlqU8Q4STEHLGCilw_Y9_11qcW8";
constexpr const char *kTvClientName = "TVHTML5";
// Mirrors yt-dlp master `_base.py`'s `tv` block: the Cobalt TVHTML5 version a
// maintained client ships. A stale one answers 400/410, which drops the caller
// to WEB.
constexpr const char *kTvClientVersion = "7.20260707.07.00";
constexpr const char *kWebClientName = "WEB";
constexpr const char *kWebClientVersion = "2.20260623.01.00";

// One InnerTube client. `extra` is appended inside context.client (no leading
// comma); `ua` is the HTTP User-Agent and, for the clients that repeat it, the
// value of context.client.userAgent; `bearer` marks the clients that accept
// the OAuth Bearer token - the TV family only, since YouTube refuses it on WEB
// and VISIONOS needs none. None of the clients here sends thirdParty.embedUrl.
struct Client
{
    const char *name;
    const char *version;
    const char *ua;
    const char *extra;
    bool ua_in_context;
    bool bearer;
    const char *id;
};

// The three User-Agents yt-dlp master `_base.py` ships, copied verbatim.
constexpr const char *kTvUserAgent =
    "Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), "
    "Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)";
constexpr const char *kSamsungUserAgent =
    "Mozilla/5.0 (SMART-TV; Linux; Tizen 2.4.0) AppleWebKit/538.1 (KHTML, like Gecko) "
    "Version/2.4.0 TV Safari/538.1";
constexpr const char *kVisionOsUserAgent =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) "
    "Version/26.0 Safari/605.1.15";

// The client the auth state selects for browse/search/next: third-party OAuth
// only gets content from the TV client, while signed out only WEB answers.
constexpr Client kWebClient = {
    kWebClientName, kWebClientVersion, kTvUserAgent, nullptr, false, false, "1"};
constexpr Client kTvClient = {kTvClientName,
                              kTvClientVersion,
                              kTvUserAgent,
                              "\"deviceMake\":\"Sony\",\"deviceModel\":\"PS5\"",
                              false,
                              true,
                              "7"};
// /player walks the clients yt-dlp master ships for the SABR era, in the order
// that answers first: VISIONOS (cookie-less, PO-token-less, still hands out
// per-format URLs), then the two TV shells that take the Bearer token, then
// WEB. Every context.client repeats the HTTP User-Agent; no client sends
// thirdParty.embedUrl. ANDROID_VR and IOS are gone: the first 403s every format
// since 2026-08-17 (yt-dlp issue #17348), the second needs a player PO token.
constexpr Client kPlayerClients[] = {
    {"VISIONOS", "1.02", kVisionOsUserAgent,
     "\"deviceMake\":\"Apple\",\"deviceModel\":\"RealityDevice17,1\",\"osName\":\"visionOS\","
     "\"osVersion\":\"26.5.23O471\"",
     true, false, "101"},
    {kTvClientName, "5.20260707", kSamsungUserAgent,
     "\"deviceMake\":\"Samsung\",\"deviceModel\":\"UKS9800\",\"osName\":\"Tizen\","
     "\"osVersion\":\"2.4.0\"",
     true, true, "7"},
    {kTvClientName, kTvClientVersion, kTvUserAgent, nullptr, true, true, "7"},
    // yt-dlp's ios_producer client supplies AVC/AAC, including videos marked
    // made-for-kids that VISIONOS refuses. It accepts no OAuth bearer token.
    {"IOS_PRODUCER", "0.147.945",
     "com.google.ios.youtubeproducer/0.147.945 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)",
     "\"deviceMake\":\"Apple\",\"deviceModel\":\"iPhone16,2\",\"osName\":\"iPhone\","
     "\"osVersion\":\"18.3.2.22D82\"",
     true, false, "92"},
    {kWebClientName, kWebClientVersion, kTvUserAgent, nullptr, false, false, "1"},
};
// YouTube answers a consent dialog instead of a feed in the EU until the
// visitor answers it. This is the "reject" answer yt-dlp and friends send;
// with it the dialog is gone (verified against the live service).
constexpr const char *kConsentCookie = "SOCS=CAI";
constexpr const std::size_t kMaxItems = 200;
// A search answer carries a handful of channels; the cap only guards a
// pathological response.
constexpr const std::size_t kMaxChannels = 24;
// A channel page carries a handful of tabs; the cap only guards a pathological
// response.
constexpr const std::size_t kMaxTabs = 16;
// The untouched player answer kept on a stream-less result is bounded: enough
// to diagnose a SABR-only answer, not a memory hazard.
constexpr const std::size_t kMaxRawBody = 1u << 20;
// One player JS is script, a few MiB; the signature timestamp is a needle in
// it, so the download is capped to the same 8 MiB limit as decipher.cpp.
constexpr const std::size_t kMaxPlayerJsBytes = 8u << 20;

// ---- tolerant JSON readers ------------------------------------------------------------------

std::string string_field(yyjson_val *obj, const char *key)
{
    yyjson_val *value = yyjson_obj_get(obj, key);
    if (yyjson_is_str(value))
    {
        const char *text = yyjson_get_str(value);
        if (text != nullptr)
            return text;
    }
    return {};
}

// Numbers arrive as JSON numbers or, in several InnerTube fields, as strings.
double number_field(yyjson_val *obj, const char *key, double fallback)
{
    yyjson_val *value = yyjson_obj_get(obj, key);
    if (yyjson_is_num(value))
        return yyjson_get_num(value);
    if (yyjson_is_str(value))
    {
        const char *text = yyjson_get_str(value);
        if (text != nullptr && *text != '\0')
            return std::strtod(text, nullptr);
    }
    return fallback;
}

long long integer_field(yyjson_val *obj, const char *key, long long fallback)
{
    yyjson_val *value = yyjson_obj_get(obj, key);
    if (yyjson_is_num(value))
        return static_cast<long long>(yyjson_get_num(value));
    if (yyjson_is_str(value))
    {
        const char *text = yyjson_get_str(value);
        if (text != nullptr && *text != '\0')
            return std::strtoll(text, nullptr, 10);
    }
    return fallback;
}

// A runs[0].text / simpleText text object ("title", "ownerText", ...).
std::string renderer_text(yyjson_val *container)
{
    yyjson_val *runs = yyjson_obj_get(container, "runs");
    if (yyjson_is_arr(runs))
    {
        yyjson_val *first = yyjson_arr_get_first(runs);
        yyjson_val *text = yyjson_obj_get(first, "text");
        if (yyjson_is_str(text))
            return yyjson_get_str(text);
    }
    yyjson_val *simple = yyjson_obj_get(container, "simpleText");
    if (yyjson_is_str(simple))
        return yyjson_get_str(simple);
    return {};
}

std::string title_text(yyjson_val *obj)
{
    static const char *const keys[] = {"title", "headline"};
    for (const char *key : keys)
    {
        yyjson_val *value = yyjson_obj_get(obj, key);
        if (yyjson_is_str(value))
        {
            const char *text = yyjson_get_str(value);
            if (text != nullptr && *text != '\0')
                return text;
        }
        else if (yyjson_is_obj(value))
        {
            std::string text = renderer_text(value);
            if (!text.empty())
                return text;
        }
    }
    return {};
}

std::string author_text(yyjson_val *obj)
{
    static const char *const keys[] = {"ownerText", "shortBylineText", "longBylineText"};
    for (const char *key : keys)
    {
        yyjson_val *value = yyjson_obj_get(obj, key);
        if (yyjson_is_obj(value))
        {
            std::string text = renderer_text(value);
            if (!text.empty())
                return text;
        }
    }
    return {};
}

// channelRenderer title: title.simpleText first, then title.runs[0].text.
std::string channel_title(yyjson_val *obj)
{
    yyjson_val *title = yyjson_obj_get(obj, "title");
    yyjson_val *simple = yyjson_obj_get(title, "simpleText");
    if (yyjson_is_str(simple))
    {
        const char *text = yyjson_get_str(simple);
        if (text != nullptr)
            return text;
    }
    return renderer_text(title);
}

// channelRenderer subscriber line. All three shapes occur in the wild:
// videoCountText.simpleText, subscriberCountText.simpleText, and either of
// those as runs[0].text. simpleText of either key wins over a runs form.
std::string subscriber_text(yyjson_val *obj)
{
    static const char *const keys[] = {"videoCountText", "subscriberCountText"};
    for (const char *key : keys)
    {
        yyjson_val *value = yyjson_obj_get(obj, key);
        yyjson_val *simple = yyjson_obj_get(value, "simpleText");
        if (yyjson_is_str(simple))
        {
            const char *text = yyjson_get_str(simple);
            if (text != nullptr && *text != '\0')
                return text;
        }
    }
    for (const char *key : keys)
    {
        std::string text = renderer_text(yyjson_obj_get(obj, key));
        if (!text.empty())
            return text;
    }
    return {};
}

// The largest entry of a thumbnails array by width; the last entry when none
// publishes a width.
std::string largest_thumbnail(yyjson_val *entries)
{
    const std::size_t count = yyjson_arr_size(entries);
    if (count == 0)
        return {};

    yyjson_val *best = yyjson_arr_get_last(entries);
    double best_width = -1.0;
    for (std::size_t index = 0; index < count; ++index)
    {
        yyjson_val *entry = yyjson_arr_get(entries, index);
        yyjson_val *width = yyjson_obj_get(entry, "width");
        const double value = yyjson_is_num(width) ? yyjson_get_num(width) : -1.0;
        if (value > best_width)
        {
            best_width = value;
            best = entry;
        }
    }

    // Channel avatars arrive protocol-relative ("//yt3.ggpht.com/..."), which
    // libcurl cannot open, so every thumbnail/sources URL leaves here with a
    // scheme.
    yyjson_val *url = yyjson_obj_get(best, "url");
    if (yyjson_is_str(url))
    {
        const char *text = yyjson_get_str(url);
        if (text != nullptr)
            return absolute_url(text);
    }
    return {};
}

// A thumbnail URL together with the width it publishes; an entry without a
// width counts as width 0.
struct AvatarCandidate
{
    std::string url;
    double width = 0.0;
};

// The widest entry of a thumbnails/sources array as a candidate, its URL
// normalised. Ties go to the first encountered.
AvatarCandidate widest_avatar(yyjson_val *entries)
{
    AvatarCandidate best;
    const std::size_t count = yyjson_arr_size(entries);
    for (std::size_t index = 0; index < count; ++index)
    {
        yyjson_val *entry = yyjson_arr_get(entries, index);
        yyjson_val *url = yyjson_obj_get(entry, "url");
        if (!yyjson_is_str(url))
            continue;
        yyjson_val *width = yyjson_obj_get(entry, "width");
        const double value = yyjson_is_num(width) ? yyjson_get_num(width) : 0.0;
        if (best.url.empty() || value > best.width)
        {
            best.url = absolute_url(yyjson_get_str(url));
            best.width = value;
        }
    }
    return best;
}

// Keep whichever candidate publishes the larger width; on a tie the first
// encountered stays.
void keep_widest(AvatarCandidate *best, const AvatarCandidate &candidate)
{
    if (!candidate.url.empty() && (best->url.empty() || candidate.width > best->width))
    {
        *best = candidate;
    }
}

std::string thumbnail_text(yyjson_val *obj)
{
    yyjson_val *thumbnail = yyjson_obj_get(obj, "thumbnail");
    return largest_thumbnail(yyjson_obj_get(thumbnail, "thumbnails"));
}

// "1:02:03" or "12:34" to seconds; anything else is 0.
double parse_clock(const char *text)
{
    if (text == nullptr)
        return 0.0;
    double total = 0.0;
    const char *cursor = text;
    for (;;)
    {
        char *end = nullptr;
        const long value = std::strtol(cursor, &end, 10);
        if (end == cursor)
            return 0.0;
        total = total * 60.0 + static_cast<double>(value);
        cursor = end;
        if (*cursor != ':')
            break;
        ++cursor;
    }
    return total;
}

double length_seconds(yyjson_val *obj)
{
    yyjson_val *text = yyjson_obj_get(obj, "lengthText");
    yyjson_val *simple = yyjson_obj_get(text, "simpleText");
    if (yyjson_is_str(simple))
        return parse_clock(yyjson_get_str(simple));
    return number_field(obj, "lengthSeconds", 0.0);
}

bool is_live(yyjson_val *obj)
{
    yyjson_val *badges = yyjson_obj_get(obj, "badges");
    const std::size_t badge_count = yyjson_arr_size(badges);
    for (std::size_t index = 0; index < badge_count; ++index)
    {
        yyjson_val *badge = yyjson_arr_get(badges, index);
        yyjson_val *renderer = yyjson_obj_get(badge, "metadataBadgeRenderer");
        yyjson_val *badge_style = yyjson_obj_get(renderer, "style");
        if (yyjson_is_str(badge_style) &&
            std::strcmp(yyjson_get_str(badge_style), "BADGE_STYLE_TYPE_LIVE_NOW") == 0)
            return true;
    }

    yyjson_val *live = yyjson_obj_get(obj, "isLiveNow");
    if (yyjson_is_bool(live) && yyjson_get_bool(live))
        return true;

    yyjson_val *overlays = yyjson_obj_get(obj, "thumbnailOverlays");
    const std::size_t overlay_count = yyjson_arr_size(overlays);
    for (std::size_t index = 0; index < overlay_count; ++index)
    {
        yyjson_val *overlay = yyjson_arr_get(overlays, index);
        yyjson_val *status = yyjson_obj_get(overlay, "thumbnailOverlayTimeStatusRenderer");
        yyjson_val *overlay_style = yyjson_obj_get(status, "style");
        if (yyjson_is_str(overlay_style) && std::strcmp(yyjson_get_str(overlay_style), "LIVE") == 0)
            return true;
    }

    yyjson_val *direct = yyjson_obj_get(obj, "thumbnailOverlayTimeStatusRenderer");
    yyjson_val *direct_style = yyjson_obj_get(direct, "style");
    if (yyjson_is_str(direct_style) && std::strcmp(yyjson_get_str(direct_style), "LIVE") == 0)
        return true;
    return false;
}

// The ad renderers whose subtrees are never entered.
bool is_ad_key(const char *name)
{
    static const char *const keys[] = {
        "adSlotRenderer",
        "adVideoRenderer",
        "playerAdRenderer",
        "promotedVideoRenderer",
        "displayAdRenderer",
        "promotedSparklesWebRenderer",
        "compactPromotedVideoRenderer",
        "inFeedAdLayoutRenderer",
    };
    for (const char *key : keys)
    {
        if (std::strcmp(name, key) == 0)
            return true;
    }
    return false;
}

// ---- the feed walker ------------------------------------------------------------------------

yyjson_val *find_object(yyjson_val *value, const char *key);

// Case-insensitive "haystack contains needle".
bool contains_text(const char *haystack, const char *needle)
{
    if (haystack == nullptr)
        return false;
    const std::size_t needle_len = std::strlen(needle);
    if (needle_len == 0)
        return true;
    for (const char *cursor = haystack; *cursor != '\0'; ++cursor)
    {
        std::size_t index = 0;
        while (index < needle_len && std::tolower(static_cast<unsigned char>(cursor[index])) ==
                                         std::tolower(static_cast<unsigned char>(needle[index])))
            ++index;
        if (index == needle_len)
            return true;
    }
    return false;
}

// Case-insensitive equality ("LIVE").
bool equals_text(const char *text, const char *other)
{
    if (text == nullptr)
        return false;
    std::size_t index = 0;
    for (; text[index] != '\0' && other[index] != '\0'; ++index)
    {
        if (std::tolower(static_cast<unsigned char>(text[index])) !=
            std::tolower(static_cast<unsigned char>(other[index])))
            return false;
    }
    return text[index] == '\0' && other[index] == '\0';
}

// The modern feed wraps a video in a lockupViewModel: richItemRenderer.content
// carries one, and the lockup object itself (contentId + metadata.
// lockupMetadataViewModel) is reached once the walker enters that content.
yyjson_val *resolve_lockup(yyjson_val *obj)
{
    yyjson_val *view_model = yyjson_obj_get(obj, "lockupViewModel");
    if (yyjson_is_obj(view_model))
        return view_model;

    yyjson_val *content_id = yyjson_obj_get(obj, "contentId");
    yyjson_val *metadata = yyjson_obj_get(obj, "metadata");
    if (yyjson_is_str(content_id) &&
        yyjson_is_obj(yyjson_obj_get(metadata, "lockupMetadataViewModel")))
        return obj;
    return nullptr;
}

// lockupMetadataViewModel.title: content, then simpleText, then runs[0].text.
std::string lockup_title(yyjson_val *metadata)
{
    yyjson_val *title = yyjson_obj_get(metadata, "title");
    yyjson_val *content = yyjson_obj_get(title, "content");
    if (yyjson_is_str(content))
    {
        const char *text = yyjson_get_str(content);
        if (text != nullptr && *text != '\0')
            return text;
    }
    yyjson_val *simple = yyjson_obj_get(title, "simpleText");
    if (yyjson_is_str(simple))
    {
        const char *text = yyjson_get_str(simple);
        if (text != nullptr && *text != '\0')
            return text;
    }
    return renderer_text(title);
}

// The author line of a lockup: the first metadata row part that is neither a
// view/subscriber count nor an upload age. Channel "Videos" tabs carry only
// counts and an age, so those lockups leave the field empty.
std::string lockup_author(yyjson_val *metadata)
{
    yyjson_val *content = yyjson_obj_get(metadata, "metadata");
    yyjson_val *view_model = yyjson_obj_get(content, "contentMetadataViewModel");
    yyjson_val *rows = yyjson_obj_get(view_model, "metadataRows");
    const std::size_t row_count = yyjson_arr_size(rows);
    for (std::size_t row = 0; row < row_count; ++row)
    {
        yyjson_val *parts = yyjson_obj_get(yyjson_arr_get(rows, row), "metadataParts");
        const std::size_t part_count = yyjson_arr_size(parts);
        for (std::size_t part = 0; part < part_count; ++part)
        {
            yyjson_val *text = yyjson_obj_get(yyjson_arr_get(parts, part), "text");
            yyjson_val *content_text = yyjson_obj_get(text, "content");
            const char *line = yyjson_is_str(content_text) ? yyjson_get_str(content_text) : nullptr;
            if (line == nullptr || *line == '\0')
                continue;
            if (contains_text(line, "views") || contains_text(line, "subscribers") ||
                contains_text(line, "watching"))
                continue;
            const std::size_t length = std::strlen(line);
            if (length >= 3 && contains_text(line + length - 3, "ago"))
                continue;
            return line;
        }
    }
    return {};
}

void add_detail(std::string *line, const std::string &part);

// The counts and age of a lockup ("832K views - 9 days ago", bullet-joined): the
// metadata parts lockup_author() passes over, joined.
std::string lockup_detail(yyjson_val *metadata)
{
    std::string out;
    yyjson_val *content = yyjson_obj_get(metadata, "metadata");
    yyjson_val *view_model = yyjson_obj_get(content, "contentMetadataViewModel");
    yyjson_val *rows = yyjson_obj_get(view_model, "metadataRows");
    const std::size_t row_count = yyjson_arr_size(rows);
    for (std::size_t row = 0; row < row_count; ++row)
    {
        yyjson_val *parts = yyjson_obj_get(yyjson_arr_get(rows, row), "metadataParts");
        const std::size_t part_count = yyjson_arr_size(parts);
        for (std::size_t part = 0; part < part_count; ++part)
        {
            yyjson_val *text = yyjson_obj_get(yyjson_arr_get(parts, part), "text");
            yyjson_val *content_text = yyjson_obj_get(text, "content");
            const char *line = yyjson_is_str(content_text) ? yyjson_get_str(content_text) : nullptr;
            if (line == nullptr || *line == '\0')
                continue;
            const std::size_t length = std::strlen(line);
            if (contains_text(line, "views") || contains_text(line, "watching") ||
                (length >= 3 && contains_text(line + length - 3, "ago")))
                add_detail(&out, line);
        }
    }
    return out;
}

// The subscriber row of a lockup metadata: the metadataParts[0].text.content
// of the row whose text ends in "subscribers".
std::string lockup_subscriber_text(yyjson_val *metadata)
{
    yyjson_val *content = yyjson_obj_get(metadata, "metadata");
    yyjson_val *view_model = yyjson_obj_get(content, "contentMetadataViewModel");
    yyjson_val *rows = yyjson_obj_get(view_model, "metadataRows");
    const std::size_t row_count = yyjson_arr_size(rows);
    for (std::size_t row = 0; row < row_count; ++row)
    {
        yyjson_val *parts = yyjson_obj_get(yyjson_arr_get(rows, row), "metadataParts");
        yyjson_val *text = yyjson_obj_get(yyjson_arr_get_first(parts), "text");
        yyjson_val *content_text = yyjson_obj_get(text, "content");
        const char *line = yyjson_is_str(content_text) ? yyjson_get_str(content_text) : nullptr;
        if (line == nullptr || *line == '\0')
            continue;
        const std::size_t length = std::strlen(line);
        if (length >= 11 && equals_text(line + length - 11, "subscribers"))
            return line;
    }
    return {};
}

std::string sources_url(yyjson_val *thumbnail_view_model)
{
    yyjson_val *image = yyjson_obj_get(thumbnail_view_model, "image");
    return largest_thumbnail(yyjson_obj_get(image, "sources"));
}

// contentImage.thumbnailViewModel.image.sources; a second look for any other
// thumbnailViewModel the lockup nests.
std::string lockup_thumbnail(yyjson_val *lockup)
{
    yyjson_val *content_image = yyjson_obj_get(lockup, "contentImage");
    std::string url = sources_url(yyjson_obj_get(content_image, "thumbnailViewModel"));
    if (!url.empty())
        return url;
    return sources_url(find_object(lockup, "thumbnailViewModel"));
}

// The first badge text that is a duration (M:SS / H:MM:SS), or "LIVE" which
// sets the live flag instead.
double lockup_length(yyjson_val *thumbnail_view_model, bool *live)
{
    yyjson_val *overlays = yyjson_obj_get(thumbnail_view_model, "overlays");
    const std::size_t overlay_count = yyjson_arr_size(overlays);
    for (std::size_t o = 0; o < overlay_count; ++o)
    {
        yyjson_val *bottom =
            yyjson_obj_get(yyjson_arr_get(overlays, o), "thumbnailBottomOverlayViewModel");
        yyjson_val *badges = yyjson_obj_get(bottom, "badges");
        const std::size_t badge_count = yyjson_arr_size(badges);
        for (std::size_t b = 0; b < badge_count; ++b)
        {
            yyjson_val *badge =
                yyjson_obj_get(yyjson_arr_get(badges, b), "thumbnailBadgeViewModel");
            const std::string style = string_field(badge, "badgeStyle");
            if (contains_text(style.c_str(), "live"))
                *live = true;

            yyjson_val *text = yyjson_obj_get(badge, "text");
            const char *label = yyjson_is_str(text) ? yyjson_get_str(text) : nullptr;
            if (label == nullptr || *label == '\0')
                continue;
            if (equals_text(label, "LIVE"))
            {
                *live = true;
                return 0.0;
            }
            if (std::strchr(label, ':') != nullptr)
            {
                const double seconds = parse_clock(label);
                if (seconds > 0.0)
                    return seconds;
            }
        }
    }
    return 0.0;
}

// A lockupViewModel video: contentId (11-char video id), title, thumbnail,
// duration badge and author line. Playlists, channels and Shorts are skipped.
void collect_lockup(yyjson_val *obj, FeedPage *page)
{
    if (page->items.size() >= kMaxItems)
        return;

    yyjson_val *lockup = resolve_lockup(obj);
    if (lockup == nullptr)
        return;

    yyjson_val *content_id = yyjson_obj_get(lockup, "contentId");
    const char *video_id = yyjson_is_str(content_id) ? yyjson_get_str(content_id) : nullptr;
    if (video_id == nullptr || std::strlen(video_id) != 11)
        return;

    const std::string content_type = string_field(lockup, "contentType");
    if (contains_text(content_type.c_str(), "playlist") ||
        contains_text(content_type.c_str(), "channel") ||
        contains_text(content_type.c_str(), "shorts"))
        return;

    for (const FeedItem &existing : page->items)
    {
        if (existing.video_id == video_id)
            return;
    }

    yyjson_val *metadata = yyjson_obj_get(lockup, "metadata");
    yyjson_val *lockup_metadata = yyjson_obj_get(metadata, "lockupMetadataViewModel");
    yyjson_val *content_image = yyjson_obj_get(lockup, "contentImage");

    FeedItem item;
    item.video_id = video_id;
    item.title = lockup_title(lockup_metadata);
    item.author = lockup_author(lockup_metadata);
    item.thumbnail_url = lockup_thumbnail(lockup);
    item.live = contains_text(content_type.c_str(), "live");
    item.length_s = lockup_length(yyjson_obj_get(content_image, "thumbnailViewModel"), &item.live);
    item.detail = lockup_detail(lockup_metadata);
    page->items.push_back(std::move(item));
}

// Every run of a text object joined ("832K views", "Harbour Choir"), or its
// simpleText / content string.
std::string full_text(yyjson_val *container)
{
    if (yyjson_is_str(container))
        return yyjson_get_str(container);
    yyjson_val *runs = yyjson_obj_get(container, "runs");
    if (yyjson_is_arr(runs))
    {
        std::string out;
        const std::size_t count = yyjson_arr_size(runs);
        for (std::size_t index = 0; index < count; ++index)
        {
            yyjson_val *text = yyjson_obj_get(yyjson_arr_get(runs, index), "text");
            if (yyjson_is_str(text))
                out += yyjson_get_str(text);
        }
        return out;
    }
    static const char *const keys[] = {"simpleText", "content"};
    for (const char *key : keys)
    {
        yyjson_val *text = yyjson_obj_get(container, key);
        if (yyjson_is_str(text))
            return yyjson_get_str(text);
    }
    return {};
}

// Appends `part` to a " • "-joined detail line.
void add_detail(std::string *line, const std::string &part)
{
    if (part.empty())
        return;
    if (!line->empty())
        *line += " \xe2\x80\xa2 ";
    *line += part;
}

// thumbnailOverlayResumePlaybackRenderer.percentDurationWatched in an
// overlays array, as 0..1; negative when absent.
float resume_progress(yyjson_val *overlays)
{
    const std::size_t count = yyjson_arr_size(overlays);
    for (std::size_t index = 0; index < count; ++index)
    {
        yyjson_val *resume = yyjson_obj_get(yyjson_arr_get(overlays, index),
                                            "thumbnailOverlayResumePlaybackRenderer");
        yyjson_val *percent = yyjson_obj_get(resume, "percentDurationWatched");
        if (yyjson_is_num(percent))
        {
            const double value = yyjson_get_num(percent) / 100.0;
            return static_cast<float>(value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value));
        }
    }
    return -1.0f;
}

// videoRenderer / gridVideoRenderer: "832K views • 9 days ago".
std::string video_detail(yyjson_val *obj)
{
    std::string line;
    std::string views = full_text(yyjson_obj_get(obj, "shortViewCountText"));
    if (views.empty())
        views = full_text(yyjson_obj_get(obj, "viewCountText"));
    add_detail(&line, views);
    add_detail(&line, full_text(yyjson_obj_get(obj, "publishedTimeText")));
    return line;
}

// The first "title" text inside a shelf header, at most `depth` objects
// down (arrays are not entered: they hold the shelf's items, not its name).
std::string header_title_in(yyjson_val *obj, int depth)
{
    if (!yyjson_is_obj(obj) || depth < 0)
        return {};
    std::string title = full_text(yyjson_obj_get(obj, "title"));
    if (!title.empty())
        return title;
    yyjson_obj_iter iter;
    yyjson_obj_iter_init(obj, &iter);
    yyjson_val *key = nullptr;
    while ((key = yyjson_obj_iter_next(&iter)) != nullptr)
    {
        yyjson_val *child = yyjson_obj_iter_get_val(key);
        if (!yyjson_is_obj(child))
            continue;
        title = header_title_in(child, depth - 1);
        if (!title.empty())
            return title;
    }
    return {};
}

// The title a shelf shows above its row: shelfRenderer.title (WEB),
// richShelfRenderer.title, or in the header the TV client sends
// (headerRenderer.shelfHeaderRenderer.avatarLockup.avatarLockupRenderer.title).
std::string shelf_title(yyjson_val *shelf)
{
    std::string title = full_text(yyjson_obj_get(shelf, "title"));
    if (!title.empty())
        return title;
    yyjson_val *header = yyjson_obj_get(shelf, "headerRenderer");
    if (!yyjson_is_obj(header))
        header = yyjson_obj_get(shelf, "header");
    return header_title_in(header, 4);
}

bool is_shelf_key(const char *name)
{
    return std::strcmp(name, "shelfRenderer") == 0 || std::strcmp(name, "richShelfRenderer") == 0;
}

// A TV tileRenderer video: contentId / onSelectCommand.watchEndpoint.videoId,
// tileMetadataRenderer title and lines (author, then views and age),
// tileHeaderRenderer thumbnail, duration / LIVE and watch progress.
// The colours of a CSS "linear-gradient(<angle>deg, #A 0%, #B 100%)", as
// left and right: 270deg runs towards the left, so #A is on the right.
void gradient_colours(const std::string &css, std::uint32_t *left, std::uint32_t *right)
{
    std::uint32_t colours[2] = {0x272727, 0x272727};
    int found = 0;
    for (std::size_t at = css.find('#'); at != std::string::npos && found < 2;
         at = css.find('#', at + 1))
    {
        if (at + 7 > css.size())
            break;
        char *end = nullptr;
        const std::string hex = css.substr(at + 1, 6);
        const unsigned long value = std::strtoul(hex.c_str(), &end, 16);
        if (end != hex.c_str() + 6)
            continue;
        colours[found++] = static_cast<std::uint32_t>(value);
    }
    const bool towards_left = css.find("270deg") != std::string::npos;
    *left = towards_left ? colours[1] : colours[0];
    *right = towards_left ? colours[0] : colours[1];
}

// A Library card: a TILE_STYLE_YTLR_WORMHOLE tile - no picture, a gradient,
// the title among the header's overlays, and a page it opens.
bool collect_card(yyjson_val *obj, FeedPage *page, const std::string &shelf)
{
    const std::string style = string_field(obj, "style");
    if (!contains_text(style.c_str(), "wormhole"))
        return false;
    yyjson_val *browse = yyjson_obj_get(yyjson_obj_get(obj, "onSelectCommand"), "browseEndpoint");
    const std::string browse_id = string_field(browse, "browseId");
    if (browse_id.empty())
        return true;
    yyjson_val *header = yyjson_obj_get(yyjson_obj_get(obj, "header"), "tileHeaderRenderer");
    FeedItem item;
    yyjson_val *overlays = yyjson_obj_get(header, "thumbnailOverlays");
    const std::size_t count = yyjson_arr_size(overlays);
    for (std::size_t i = 0; i < count && item.title.empty(); ++i)
    {
        yyjson_val *meta = yyjson_obj_get(yyjson_arr_get(overlays, i), "tileMetadataRenderer");
        item.title = full_text(yyjson_obj_get(meta, "title"));
    }
    if (item.title.empty())
        item.title = full_text(yyjson_obj_get(
            yyjson_obj_get(yyjson_obj_get(obj, "metadata"), "tileMetadataRenderer"), "title"));
    if (item.title.empty())
        return true;
    for (const FeedItem &existing : page->items)
    {
        if (existing.card && existing.browse_id == browse_id && existing.shelf == shelf)
            return true;
    }
    item.card = true;
    item.browse_id = browse_id;
    item.browse_params = string_field(browse, "params");
    gradient_colours(string_field(header, "backgroundGradient"), &item.card_left, &item.card_right);
    item.shelf = shelf;
    page->items.push_back(std::move(item));
    return true;
}

void collect_tile(yyjson_val *obj, FeedPage *page, const std::string &shelf)
{
    if (page->items.size() >= kMaxItems)
        return;
    if (collect_card(obj, page, shelf))
        return;
    yyjson_val *metadata = yyjson_obj_get(yyjson_obj_get(obj, "metadata"), "tileMetadataRenderer");
    if (!yyjson_is_obj(metadata))
        return;
    // Videos, and the mixes / playlists that open on a video (they play that
    // first video); channels and Shorts are left out.
    const std::string content_type = string_field(obj, "contentType");
    const bool playlist = contains_text(content_type.c_str(), "playlist");
    if (!content_type.empty() && !contains_text(content_type.c_str(), "video") && !playlist)
        return;

    yyjson_val *watch = yyjson_obj_get(yyjson_obj_get(obj, "onSelectCommand"), "watchEndpoint");
    if (yyjson_obj_get(yyjson_obj_get(obj, "onSelectCommand"), "reelWatchEndpoint") != nullptr)
        return;
    std::string video_id = string_field(watch, "videoId");
    if (video_id.empty() && !playlist)
        video_id = string_field(obj, "contentId");
    // A playlist that opens its own page (the Library's "Playlists" shelf)
    // instead of a first video.
    yyjson_val *browse = yyjson_obj_get(yyjson_obj_get(obj, "onSelectCommand"), "browseEndpoint");
    const std::string browse_id =
        playlist && video_id.empty() ? string_field(browse, "browseId") : std::string();
    if (video_id.size() != 11 && browse_id.empty())
        return;
    // A video may sit on several shelves (the TV home repeats a new upload
    // under "Recently uploaded"); only a repeat inside one shelf is dropped.
    for (const FeedItem &existing : page->items)
    {
        if (existing.shelf == shelf &&
            (browse_id.empty() ? existing.video_id == video_id : existing.browse_id == browse_id))
            return;
    }

    FeedItem item;
    item.video_id = browse_id.empty() ? video_id : std::string();
    item.browse_id = browse_id;
    item.browse_params = browse_id.empty() ? std::string() : string_field(browse, "params");
    item.title = full_text(yyjson_obj_get(metadata, "title"));
    if (item.title.empty())
        return;

    yyjson_val *lines = yyjson_obj_get(metadata, "lines");
    const std::size_t line_count = yyjson_arr_size(lines);
    for (std::size_t l = 0; l < line_count; ++l)
    {
        yyjson_val *line_items =
            yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(lines, l), "lineRenderer"), "items");
        std::string text;
        const std::size_t item_count = yyjson_arr_size(line_items);
        for (std::size_t i = 0; i < item_count; ++i)
        {
            yyjson_val *line_item =
                yyjson_obj_get(yyjson_arr_get(line_items, i), "lineItemRenderer");
            std::string part = full_text(yyjson_obj_get(line_item, "text"));
            // The separators arrive as items of their own ("•").
            if (part.empty() || part == "\xe2\x80\xa2" || part == " \xe2\x80\xa2 ")
                continue;
            add_detail(&text, part);
        }
        if (text.empty())
            continue;
        const bool counts = contains_text(text.c_str(), "views") ||
                            contains_text(text.c_str(), "watching") ||
                            contains_text(text.c_str(), " ago");
        if (item.author.empty() && item.detail.empty() && !counts)
            item.author = std::move(text);
        else
            add_detail(&item.detail, text);
    }

    yyjson_val *header = yyjson_obj_get(yyjson_obj_get(obj, "header"), "tileHeaderRenderer");
    item.thumbnail_url = thumbnail_text(header);
    yyjson_val *overlays = yyjson_obj_get(header, "thumbnailOverlays");
    const std::size_t overlay_count = yyjson_arr_size(overlays);
    for (std::size_t o = 0; o < overlay_count; ++o)
    {
        yyjson_val *status =
            yyjson_obj_get(yyjson_arr_get(overlays, o), "thumbnailOverlayTimeStatusRenderer");
        if (!yyjson_is_obj(status))
            continue;
        const std::string style = string_field(status, "style");
        const std::string label = full_text(yyjson_obj_get(status, "text"));
        if (equals_text(style.c_str(), "LIVE") || equals_text(label.c_str(), "LIVE"))
            item.live = true;
        else if (label.find(':') != std::string::npos && item.length_s <= 0.0)
            item.length_s = parse_clock(label.c_str());
        else if (!label.empty() && item.label.empty())
            item.label = label; // "Mix", "25 videos"
    }
    item.progress = resume_progress(overlays);
    if (!item.browse_id.empty() && item.label.empty())
        item.label = "Playlist";
    item.shelf = shelf;
    page->items.push_back(std::move(item));
}

void collect_item(yyjson_val *obj, FeedPage *page)
{
    if (page->items.size() >= kMaxItems)
        return;

    yyjson_val *navigation = yyjson_obj_get(obj, "navigationEndpoint");
    if (yyjson_obj_get(navigation, "reelWatchEndpoint") != nullptr)
        return;

    yyjson_val *video = yyjson_obj_get(obj, "videoId");
    if (!yyjson_is_str(video))
        return;
    const char *video_id = yyjson_get_str(video);
    if (video_id == nullptr || *video_id == '\0')
        return;

    std::string title = title_text(obj);
    if (title.empty())
        return;

    for (const FeedItem &existing : page->items)
    {
        if (existing.video_id == video_id)
            return;
    }

    FeedItem item;
    item.video_id = video_id;
    item.title = std::move(title);
    item.author = author_text(obj);
    item.thumbnail_url = thumbnail_text(obj);
    item.length_s = length_seconds(obj);
    item.live = is_live(obj);
    item.detail = video_detail(obj);
    item.progress = resume_progress(yyjson_obj_get(obj, "thumbnailOverlays"));
    page->items.push_back(std::move(item));
}

// A channelRenderer: the avatar/name/subscriber line a search answered with.
// It never has a videoId, so the video walker ignores it; channels and videos
// stay independent lists.
void collect_channel(yyjson_val *obj, FeedPage *page)
{
    if (page->channels.size() >= kMaxChannels)
        return;

    std::string channel_id = string_field(obj, "channelId");
    if (channel_id.empty())
        return;

    for (const ChannelItem &existing : page->channels)
    {
        if (existing.channel_id == channel_id)
            return;
    }

    ChannelItem item;
    item.channel_id = std::move(channel_id);
    item.name = channel_title(obj);
    item.thumbnail_url = thumbnail_text(obj);
    item.subscribers = subscriber_text(obj);
    page->channels.push_back(std::move(item));
}

// A channel in the TV client's answer is a lockupViewModel whose contentType
// is LOCKUP_CONTENT_TYPE_CHANNEL: contentId, lockupMetadataViewModel title and
// subscriber row, contentImage avatar. The video lockup reader skips channels,
// so the two lists stay independent.
void collect_channel_lockup(yyjson_val *obj, FeedPage *page)
{
    if (page->channels.size() >= kMaxChannels)
        return;

    yyjson_val *lockup = resolve_lockup(obj);
    if (lockup == nullptr)
        return;

    const std::string content_type = string_field(lockup, "contentType");
    if (!contains_text(content_type.c_str(), "channel"))
        return;

    std::string channel_id = string_field(lockup, "contentId");
    if (channel_id.empty())
        return;

    for (const ChannelItem &existing : page->channels)
    {
        if (existing.channel_id == channel_id)
            return;
    }

    yyjson_val *metadata =
        yyjson_obj_get(yyjson_obj_get(lockup, "metadata"), "lockupMetadataViewModel");

    ChannelItem item;
    item.channel_id = std::move(channel_id);
    item.name = lockup_title(metadata);
    item.thumbnail_url = lockup_thumbnail(lockup);
    item.subscribers = lockup_subscriber_text(metadata);
    page->channels.push_back(std::move(item));
}

// The tabs of a TV secondary navigation: "All", the subscribed channels,
// and unselectable headings such as "A-Z".
void collect_nav(yyjson_val *section, FeedPage *page)
{
    yyjson_val *tabs = yyjson_obj_get(section, "tabs");
    const std::size_t count = yyjson_arr_size(tabs);
    for (std::size_t i = 0; i < count; ++i)
    {
        yyjson_val *tab = yyjson_obj_get(yyjson_arr_get(tabs, i), "tabRenderer");
        if (!yyjson_is_obj(tab))
            continue;
        FeedNavEntry entry;
        entry.title = full_text(yyjson_obj_get(tab, "title"));
        if (entry.title.empty())
            continue;
        yyjson_val *unselectable = yyjson_obj_get(tab, "unselectable");
        entry.section = yyjson_is_bool(unselectable) && yyjson_get_bool(unselectable);
        entry.thumbnail_url = thumbnail_text(tab);
        yyjson_val *browse = yyjson_obj_get(yyjson_obj_get(tab, "endpoint"), "browseEndpoint");
        entry.params = string_field(browse, "params");
        const std::string style = string_field(yyjson_obj_get(tab, "presentationStyle"), "style");
        entry.fresh = contains_text(style.c_str(), "new_content");
        page->nav.push_back(std::move(entry));
    }
}

void walk_feed(yyjson_val *value, FeedPage *page, std::string *continuation,
               const std::string &shelf = {})
{
    if (yyjson_is_obj(value))
    {
        const std::size_t before = page->items.size();
        collect_item(value, page);
        collect_lockup(value, page);
        collect_tile(value, page, shelf);
        for (std::size_t index = before; index < page->items.size(); ++index)
            page->items[index].shelf = shelf;

        yyjson_obj_iter iter;
        yyjson_obj_iter_init(value, &iter);
        yyjson_val *key = nullptr;
        while ((key = yyjson_obj_iter_next(&iter)) != nullptr)
        {
            const char *name = yyjson_get_str(key);
            if (name == nullptr || is_ad_key(name) || std::strcmp(name, "reelShelfRenderer") == 0 ||
                std::strcmp(name, "reelItemRenderer") == 0 ||
                std::strcmp(name, "shortsShelfRenderer") == 0 ||
                std::strcmp(name, "shortsLockupViewModel") == 0 ||
                std::strcmp(name, "shortsLockupViewModelV2") == 0)
                continue;
            yyjson_val *child = yyjson_obj_iter_get_val(key);
            if (std::strcmp(name, "channelRenderer") == 0)
                collect_channel(child, page);
            if (std::strcmp(name, "lockupViewModel") == 0)
                collect_channel_lockup(child, page);
            if (std::strcmp(name, "continuationCommand") == 0)
            {
                yyjson_val *token = yyjson_obj_get(child, "token");
                if (yyjson_is_str(token))
                    *continuation = yyjson_get_str(token);
            }
            // The TV client names the next page of shelves on the shelf list
            // itself (sectionListRenderer on the first page,
            // sectionListContinuation on the next ones). A shelf's own
            // horizontalListRenderer carries a token too, for more tiles in
            // that row: that one is not the page's.
            if (std::strcmp(name, "sectionListRenderer") == 0 ||
                std::strcmp(name, "sectionListContinuation") == 0)
            {
                yyjson_val *list = yyjson_obj_get(child, "continuations");
                yyjson_val *next =
                    yyjson_obj_get(yyjson_arr_get_first(list), "nextContinuationData");
                yyjson_val *token = yyjson_obj_get(next, "continuation");
                if (yyjson_is_str(token))
                    *continuation = yyjson_get_str(token);
            }
            // A row of a shelf names where its next tiles come from; the
            // token goes on the last item the row gave.
            if ((std::strcmp(name, "horizontalListRenderer") == 0 ||
                 std::strcmp(name, "horizontalListContinuation") == 0) &&
                yyjson_is_obj(child))
            {
                yyjson_val *list = yyjson_obj_get(child, "continuations");
                yyjson_val *next =
                    yyjson_obj_get(yyjson_arr_get_first(list), "nextContinuationData");
                yyjson_val *token = yyjson_obj_get(next, "continuation");
                const std::size_t first = page->items.size();
                walk_feed(child, page, continuation, shelf);
                if (yyjson_is_str(token) && page->items.size() > first)
                    page->items.back().row_more = yyjson_get_str(token);
                continue;
            }
            if (std::strcmp(name, "tvSecondaryNavSectionRenderer") == 0)
                collect_nav(child, page);
            if (is_shelf_key(name) && yyjson_is_obj(child))
            {
                // A shelf names what is under it; one without a title keeps
                // the name of the shelf around it.
                const std::string title = shelf_title(child);
                walk_feed(child, page, continuation, title.empty() ? shelf : title);
                continue;
            }
            walk_feed(child, page, continuation, shelf);
        }
        return;
    }

    if (yyjson_is_arr(value))
    {
        const std::size_t count = yyjson_arr_size(value);
        for (std::size_t index = 0; index < count; ++index)
            walk_feed(yyjson_arr_get(value, index), page, continuation, shelf);
    }
}

// ---- the channel-page readers ---------------------------------------------------------------

// The first object under `key`, ad subtrees skipped. A channel header hides
// the name, avatar and subscriber line under different renderers per client,
// so the search is a walk rather than a fixed path.
yyjson_val *find_object(yyjson_val *value, const char *key)
{
    if (yyjson_is_obj(value))
    {
        yyjson_obj_iter iter;
        yyjson_obj_iter_init(value, &iter);
        yyjson_val *entry = nullptr;
        while ((entry = yyjson_obj_iter_next(&iter)) != nullptr)
        {
            const char *name = yyjson_get_str(entry);
            if (name == nullptr || is_ad_key(name))
                continue;
            yyjson_val *child = yyjson_obj_iter_get_val(entry);
            if (std::strcmp(name, key) == 0 && yyjson_is_obj(child))
                return child;
            yyjson_val *found = find_object(child, key);
            if (found != nullptr)
                return found;
        }
        return nullptr;
    }
    if (yyjson_is_arr(value))
    {
        const std::size_t count = yyjson_arr_size(value);
        for (std::size_t index = 0; index < count; ++index)
        {
            yyjson_val *found = find_object(yyjson_arr_get(value, index), key);
            if (found != nullptr)
                return found;
        }
    }
    return nullptr;
}

// A string field or a text object (simpleText / runs[0].text).
std::string text_of(yyjson_val *value)
{
    if (yyjson_is_str(value))
        return yyjson_get_str(value);
    if (yyjson_is_obj(value))
        return renderer_text(value);
    return {};
}

// The first text that carries `needle`, wherever the response hides it.
std::string find_text_containing(yyjson_val *value, const char *needle)
{
    if (yyjson_is_obj(value))
    {
        static const char *const keys[] = {"simpleText", "content"};
        for (const char *key : keys)
        {
            yyjson_val *text = yyjson_obj_get(value, key);
            if (yyjson_is_str(text))
            {
                const char *string = yyjson_get_str(text);
                if (string != nullptr && std::strstr(string, needle) != nullptr)
                    return string;
            }
        }
        std::string runs = renderer_text(value);
        if (runs.find(needle) != std::string::npos)
            return runs;

        yyjson_obj_iter iter;
        yyjson_obj_iter_init(value, &iter);
        yyjson_val *entry = nullptr;
        while ((entry = yyjson_obj_iter_next(&iter)) != nullptr)
        {
            const char *name = yyjson_get_str(entry);
            if (name == nullptr || is_ad_key(name))
                continue;
            std::string found = find_text_containing(yyjson_obj_iter_get_val(entry), needle);
            if (!found.empty())
                return found;
        }
        return {};
    }
    if (yyjson_is_arr(value))
    {
        const std::size_t count = yyjson_arr_size(value);
        for (std::size_t index = 0; index < count; ++index)
        {
            std::string found = find_text_containing(yyjson_arr_get(value, index), needle);
            if (!found.empty())
                return found;
        }
    }
    return {};
}

// pageHeaderViewModel.title: a plain text object, or the dynamic text the
// channel header carries on the web.
std::string header_title(yyjson_val *header)
{
    yyjson_val *title = yyjson_obj_get(header, "title");
    std::string direct = text_of(title);
    if (!direct.empty())
        return direct;
    yyjson_val *dynamic = yyjson_obj_get(title, "dynamicTextViewModel");
    yyjson_val *text = yyjson_obj_get(dynamic, "text");
    yyjson_val *content = yyjson_obj_get(text, "content");
    if (yyjson_is_str(content))
        return yyjson_get_str(content);
    return {};
}

void collect_tab(yyjson_val *tab, ChannelPage *page)
{
    std::string title = text_of(yyjson_obj_get(tab, "title"));
    if (title.empty())
        return;

    ChannelTab entry;
    entry.title = std::move(title);
    yyjson_val *endpoint = yyjson_obj_get(tab, "endpoint");
    yyjson_val *browse = yyjson_obj_get(endpoint, "browseEndpoint");
    entry.params = string_field(browse, "params");
    if (entry.params.empty())
        entry.params = string_field(tab, "params");
    yyjson_val *selected = yyjson_obj_get(tab, "selected");
    entry.selected = yyjson_is_bool(selected) && yyjson_get_bool(selected);

    for (const ChannelTab &existing : page->tabs)
    {
        if (existing.title == entry.title && existing.params == entry.params)
            return;
    }
    page->tabs.push_back(std::move(entry));
}

// Every tabRenderer of the response, in encounter order.
void walk_tabs(yyjson_val *value, ChannelPage *page)
{
    if (page->tabs.size() >= kMaxTabs)
        return;
    if (yyjson_is_obj(value))
    {
        yyjson_val *tab = yyjson_obj_get(value, "tabRenderer");
        if (yyjson_is_obj(tab))
            collect_tab(tab, page);

        yyjson_obj_iter iter;
        yyjson_obj_iter_init(value, &iter);
        yyjson_val *entry = nullptr;
        while ((entry = yyjson_obj_iter_next(&iter)) != nullptr)
        {
            const char *name = yyjson_get_str(entry);
            if (name == nullptr || is_ad_key(name))
                continue;
            walk_tabs(yyjson_obj_iter_get_val(entry), page);
        }
        return;
    }
    if (yyjson_is_arr(value))
    {
        const std::size_t count = yyjson_arr_size(value);
        for (std::size_t index = 0; index < count; ++index)
            walk_tabs(yyjson_arr_get(value, index), page);
    }
}

std::string channel_name_from(yyjson_val *root)
{
    yyjson_val *metadata = find_object(root, "channelMetadataRenderer");
    if (metadata != nullptr)
    {
        std::string title = text_of(yyjson_obj_get(metadata, "title"));
        if (!title.empty())
            return title;
    }

    yyjson_val *header = find_object(root, "pageHeaderViewModel");
    if (header != nullptr)
    {
        std::string title = header_title(header);
        if (!title.empty())
            return title;
    }

    // The header sometimes only names the handle ("@name").
    yyjson_val *handle = find_object(root, "channelHandle");
    if (handle != nullptr)
    {
        std::string text = text_of(yyjson_obj_get(handle, "text"));
        if (!text.empty())
            return text;
    }
    return {};
}

std::string channel_avatar_from(yyjson_val *root)
{
    yyjson_val *header = find_object(root, "pageHeaderViewModel");

    // The channel page carries the same avatar in several shapes that differ in
    // resolution, so collect every candidate and hand back the widest one. On
    // equal widths the first shape encountered wins, the decorated avatar
    // first.
    AvatarCandidate best;

    // The web header nests the decorated avatar deepest.
    if (header != nullptr)
    {
        yyjson_val *image = yyjson_obj_get(header, "image");
        yyjson_val *decorated = yyjson_obj_get(image, "decoratedAvatarViewModel");
        yyjson_val *avatar = yyjson_obj_get(decorated, "avatar");
        yyjson_val *avatar_view = yyjson_obj_get(avatar, "avatarViewModel");
        yyjson_val *sources = yyjson_obj_get(yyjson_obj_get(avatar_view, "image"), "sources");
        keep_widest(&best, widest_avatar(sources));
    }

    // The legacy channel metadata avatar.
    yyjson_val *metadata = find_object(root, "channelMetadataRenderer");
    if (metadata != nullptr)
    {
        yyjson_val *avatar = yyjson_obj_get(metadata, "avatar");
        keep_widest(&best, widest_avatar(yyjson_obj_get(avatar, "thumbnails")));
    }

    // The plain header thumbnail.
    if (header != nullptr)
    {
        yyjson_val *thumbnail = yyjson_obj_get(header, "thumbnail");
        keep_widest(&best, widest_avatar(yyjson_obj_get(thumbnail, "thumbnails")));
    }

    // Any other avatar object the response nests (a header avatar with a
    // thumbnails array, or an avatar wrapping another avatar).
    yyjson_val *avatar = find_object(root, "avatar");
    if (avatar != nullptr)
    {
        AvatarCandidate candidate = widest_avatar(yyjson_obj_get(avatar, "thumbnails"));
        if (candidate.url.empty())
        {
            yyjson_val *nested = yyjson_obj_get(avatar, "avatar");
            candidate = widest_avatar(yyjson_obj_get(nested, "thumbnails"));
        }
        keep_widest(&best, candidate);
    }
    return best.url;
}

std::string channel_subscribers_from(yyjson_val *root)
{
    yyjson_val *count = find_object(root, "subscriberCountText");
    if (count != nullptr)
    {
        std::string text = text_of(count);
        if (!text.empty())
            return text;
    }
    // The page header renders the line as one metadata row part.
    return find_text_containing(root, "subscriber");
}

std::string first_error_message(yyjson_val *root)
{
    yyjson_val *error = yyjson_obj_get(root, "error");
    yyjson_val *message = yyjson_obj_get(error, "message");
    if (yyjson_is_str(message))
        return yyjson_get_str(message);

    yyjson_val *context = yyjson_obj_get(root, "responseContext");
    yyjson_val *errors = yyjson_obj_get(context, "errors");
    yyjson_val *first = yyjson_arr_get_first(errors);
    yyjson_val *error_message = yyjson_obj_get(first, "message");
    if (yyjson_is_str(error_message))
        return yyjson_get_str(error_message);

    yyjson_val *context_error = yyjson_obj_get(context, "error");
    yyjson_val *context_message = yyjson_obj_get(context_error, "message");
    if (yyjson_is_str(context_message))
        return yyjson_get_str(context_message);
    return {};
}

bool has_error_field(yyjson_val *root)
{
    if (yyjson_is_obj(yyjson_obj_get(root, "error")))
        return true;
    yyjson_val *context = yyjson_obj_get(root, "responseContext");
    if (yyjson_is_obj(context))
    {
        if (yyjson_is_arr(yyjson_obj_get(context, "errors")))
            return true;
        if (yyjson_is_obj(yyjson_obj_get(context, "error")))
            return true;
    }
    return false;
}

// ---- format readers -------------------------------------------------------------------------

Codec classify_codec(std::string_view mime)
{
    const auto has = [mime](std::string_view needle)
    { return mime.find(needle) != std::string_view::npos; };
    // An audio mime carries only audio codec names, so those are checked
    // first there; a video (or muxed) mime is classified as video.
    if (mime.rfind("audio/", 0) == 0)
    {
        if (has("opus"))
            return Codec::opus;
        if (has("mp4a"))
            return Codec::aac;
    }
    if (has("av01"))
        return Codec::av1;
    if (has("vp9") || has("vp09"))
        return Codec::vp9;
    if (has("avc1"))
        return Codec::avc;
    if (has("opus"))
        return Codec::opus;
    if (has("mp4a"))
        return Codec::aac;
    return Codec::unknown;
}

// The value of one hex digit, -1 when the character is not one.
int hex_digit(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

std::string percent_decode(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] == '%' && index + 2 < text.size())
        {
            const int high = hex_digit(text[index + 1]);
            const int low = hex_digit(text[index + 2]);
            if (high >= 0 && low >= 0)
            {
                out += static_cast<char>((high << 4) | low);
                index += 2;
                continue;
            }
        }
        out += text[index];
    }
    return out;
}

// One "key=value" field of a urlencoded query string, percent-decoded. A
// literal '+' is kept: signatureCipher encodes it as %2B when it belongs to a
// signature. The response never nests these in JSON, so they are read by hand.
std::string query_field(std::string_view query, std::string_view key)
{
    std::size_t at = 0;
    while (at < query.size())
    {
        const std::size_t end = query.find('&', at);
        const std::size_t length = end == std::string_view::npos ? query.size() - at : end - at;
        const std::string_view pair = query.substr(at, length);
        const std::size_t equals = pair.find('=');
        if (equals != std::string_view::npos && pair.substr(0, equals) == key)
            return percent_decode(pair.substr(equals + 1));
        if (end == std::string_view::npos)
            break;
        at = end + 1;
    }
    return {};
}

// The host of a stream URL ("rr1---sn-example.googlevideo.com"): naming the
// googlevideo node that has to serve - or refuse, 403 - a format is what makes
// a refusal diagnosable in yt.log. Empty when the URL carries none.
std::string url_host(std::string_view url)
{
    const std::size_t scheme = url.find("://");
    const std::size_t start = scheme == std::string_view::npos ? 0 : scheme + 3;
    const std::size_t end = url.find_first_of("/?#", start);
    return std::string(
        url.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
}

bool read_format(yyjson_val *obj, Format *format)
{
    if (!yyjson_is_obj(obj))
        return false;

    // A format is offered either with a plain `url` or, once the client gates
    // playback behind the player's signature, as `signatureCipher` (older
    // answers: `cipher`) - the unsigned base URL plus the scrambled signature
    // and the query parameter it belongs to. Both stay candidates: selection
    // may pick a ciphered one, the Descrambler turns it into the playable URL
    // before it is opened.
    std::string base = string_field(obj, "url");
    if (base.empty())
    {
        std::string cipher = string_field(obj, "signatureCipher");
        if (cipher.empty())
            cipher = string_field(obj, "cipher");
        if (!cipher.empty())
        {
            base = query_field(cipher, "url");
            format->cipher_s = query_field(cipher, "s");
            format->cipher_sp = query_field(cipher, "sp");
            format->cipher_url = base;
            format->ciphered = true;
        }
    }
    // Without a URL - or, for a ciphered one, without the signature to
    // descramble - there is nothing to open.
    if (base.empty() || (format->ciphered && format->cipher_s.empty()))
        return false;

    // A ciphered format keeps the unsigned base URL here as well, so stream
    // selection sees it as an ordinary candidate.
    format->url = base;
    format->itag = static_cast<int>(integer_field(obj, "itag", 0));
    const std::string mime = string_field(obj, "mimeType");
    format->codec = classify_codec(mime);
    // vp09.<profile>.<level>.<bit depth>: profile 2 is 10/12-bit.
    format->high_bit_depth =
        format->codec == Codec::vp9 && mime.find("vp09.02") != std::string::npos;
    // av01.<profile>.<level><tier>.<bit depth>: 10 or 12 is HDR material.
    if (format->codec == Codec::av1)
    {
        const std::size_t at = mime.find("av01.");
        if (at != std::string::npos)
        {
            std::size_t dot = at;
            for (int field = 0; field < 3 && dot != std::string::npos; ++field)
                dot = mime.find('.', dot + 1);
            if (dot != std::string::npos && mime.compare(dot + 1, 2, "08") != 0 &&
                std::isdigit(static_cast<unsigned char>(mime[dot + 1])))
                format->high_bit_depth = true;
        }
    }
    format->width = static_cast<int>(integer_field(obj, "width", 0));
    format->height = static_cast<int>(integer_field(obj, "height", 0));
    format->fps = number_field(obj, "fps", 0.0);
    format->bitrate = integer_field(obj, "bitrate", 0);
    format->content_length = integer_field(obj, "contentLength", 0);
    format->sample_rate = static_cast<int>(integer_field(obj, "audioSampleRate", 0));
    yyjson_val *track = yyjson_obj_get(obj, "audioTrack");
    if (yyjson_is_obj(track))
    {
        format->audio_track = string_field(track, "id");
        format->audio_track_name = string_field(track, "displayName");
        yyjson_val *is_default = yyjson_obj_get(track, "audioIsDefault");
        format->audio_default = yyjson_is_bool(is_default) && yyjson_get_bool(is_default);
    }
    yyjson_val *drc = yyjson_obj_get(obj, "isDrc");
    format->audio_drc = yyjson_is_bool(drc) && yyjson_get_bool(drc);
    return true;
}

// ---- request-body helpers -------------------------------------------------------------------

void append_json_string(std::string &out, std::string_view text)
{
    out += '"';
    for (char ch : text)
    {
        const unsigned char byte = static_cast<unsigned char>(ch);
        switch (ch)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        default:
            if (byte < 0x20)
            {
                static const char hex[] = "0123456789abcdef";
                out += "\\u00";
                out += hex[(byte >> 4) & 0x0f];
                out += hex[byte & 0x0f];
            }
            else
                out += ch;
            break;
        }
    }
    out += '"';
}

std::string field_string(const char *name, std::string_view value)
{
    std::string out;
    out += '"';
    out += name;
    out += "\":";
    append_json_string(out, value);
    return out;
}

} // namespace

// ---- the parsers (the unit-test seam) -------------------------------------------------------

bool parse_feed_page(std::string_view json, FeedPage *page)
{
    if (page == nullptr)
        return false;
    page->items.clear();
    page->channels.clear();
    page->nav.clear();
    page->continuation.clear();
    page->error.clear();
    if (json.empty())
    {
        page->error = "bad json";
        return false;
    }

    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
    {
        page->error = "bad json";
        return false;
    }

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root))
    {
        page->error = "bad json";
        yyjson_doc_free(doc);
        return false;
    }

    std::string continuation;
    walk_feed(root, page, &continuation);

    // An empty page carrying an error is an error; an empty page without one
    // is the end of the feed.
    if (page->items.empty() && has_error_field(root))
    {
        std::string message = first_error_message(root);
        page->error = message.empty() ? "no items" : message;
    }
    if (!continuation.empty())
        page->continuation = std::move(continuation);

    yyjson_doc_free(doc);
    return page->error.empty();
}

bool parse_channel_page(std::string_view json, ChannelPage *page)
{
    if (page == nullptr)
        return false;
    *page = ChannelPage{};
    if (json.empty())
    {
        page->error = "bad json";
        return false;
    }

    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
    {
        page->error = "bad json";
        return false;
    }

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root))
    {
        page->error = "bad json";
        yyjson_doc_free(doc);
        return false;
    }

    walk_tabs(root, page);
    if (!page->tabs.empty())
    {
        bool any_selected = false;
        for (const ChannelTab &tab : page->tabs)
            any_selected = any_selected || tab.selected;
        if (!any_selected)
            page->tabs[0].selected = true;
    }

    // A header field that the response does not carry stays empty rather than
    // failing the page: the tabs and the videos are still usable.
    page->channel.name = channel_name_from(root);
    page->channel.thumbnail_url = channel_avatar_from(root);
    page->channel.subscribers = channel_subscribers_from(root);

    FeedPage feed;
    std::string continuation;
    walk_feed(root, &feed, &continuation);
    page->items = std::move(feed.items);
    if (!continuation.empty())
        page->continuation = std::move(continuation);

    if (page->items.empty() && has_error_field(root))
    {
        std::string message = first_error_message(root);
        page->error = message.empty() ? "no items" : message;
    }

    yyjson_doc_free(doc);
    return page->error.empty();
}

// A one-line census of a client's formats: total, the per-codec split, how
// many carry a plain URL versus only a cipher, the tallest video, and the
// googlevideo host(s) the URLs point at. Used both for the per-client log line
// and the no-stream failure text, so the log and the screen describe the same
// answer - and yt.log shows which kind of URL the formats carry and where it
// would have to be served from.
std::string format_summary(const std::vector<Format> &formats)
{
    std::size_t avc = 0;
    std::size_t vp9 = 0;
    std::size_t av1 = 0;
    std::size_t other = 0;
    std::size_t plain = 0;
    std::size_t ciphered = 0;
    int max_height = 0;
    std::vector<std::string> hosts; // the distinct URL hosts
    for (const Format &format : formats)
    {
        switch (format.codec)
        {
        case Codec::avc:
            ++avc;
            break;
        case Codec::vp9:
            ++vp9;
            break;
        case Codec::av1:
            ++av1;
            break;
        default:
            ++other;
            break;
        }
        if (format.ciphered)
            ++ciphered;
        else
            ++plain;
        if (is_video_codec(format.codec) && format.height > max_height)
            max_height = format.height;
        const std::string host = url_host(format.url);
        if (host.empty())
            continue;
        bool known = false;
        for (const std::string &seen : hosts)
        {
            if (seen == host)
            {
                known = true;
                break;
            }
        }
        if (!known)
            hosts.push_back(host);
    }
    std::string host_list;
    for (const std::string &host : hosts)
    {
        if (!host_list.empty())
            host_list += ",";
        host_list += host;
    }
    if (host_list.empty())
        host_list = "none";

    return std::to_string(formats.size()) + " formats: " + std::to_string(avc) + " avc, " +
           std::to_string(vp9) + " vp9, " + std::to_string(av1) + " av1, " + std::to_string(other) +
           " other, " + std::to_string(plain) + " plain, " + std::to_string(ciphered) +
           " ciphered, max " + std::to_string(max_height) + "p, host " + host_list;
}

// One short line naming a format and the kind of URL it carries:
// "itag=137 1080p AVC (ciphered)". The service puts it in front of the ffmpeg
// text when an open fails, so a 403 names the format and its kind instead of
// the bare demuxer string. nullptr becomes "none".
std::string describe_format(const Format *format)
{
    if (format == nullptr)
        return "none";
    std::string text = "itag=" + std::to_string(format->itag);
    if (format->height > 0)
        text += " " + std::to_string(format->height) + "p";
    text += " ";
    text += codec_label(format->codec);
    text += format->ciphered ? " (ciphered)" : " (plain)";
    return text;
}

// yt-dlp's `(?:signatureTimestamp|sts)\s*:\s*(?P<sts>[0-9]{5})`, by hand: the
// player JS is megabytes, and <regex> would walk it again with no gain. Like
// the regex it is unanchored, so a longer digit run still yields its first
// five digits, and the earliest of the two keys wins.
std::string tv_player_js_url(std::string_view build)
{
    return "https://www.youtube.com/s/player/" + std::string(build) +
           "/tv-player-ias.vflset/tv-player-ias.js";
}

std::string current_player_js_url(std::string_view iframe_api)
{
    constexpr std::string_view kKey = "player";
    constexpr std::size_t kBuildLength = 8;
    for (std::size_t at = iframe_api.find(kKey); at != std::string_view::npos;
         at = iframe_api.find(kKey, at + kKey.size()))
    {
        // The path is written "\/s\/player\/<build>\/" inside a script string.
        std::size_t pos = at + kKey.size();
        if (pos < iframe_api.size() && iframe_api[pos] == '\\')
            ++pos;
        if (pos >= iframe_api.size() || iframe_api[pos] != '/')
            continue;
        const std::string_view build = iframe_api.substr(++pos, kBuildLength);
        const std::size_t end = pos + build.size();
        if (build.size() != kBuildLength ||
            build.find_first_not_of("0123456789abcdef") != std::string_view::npos ||
            end >= iframe_api.size() || (iframe_api[end] != '\\' && iframe_api[end] != '/'))
            continue;
        return tv_player_js_url(build);
    }
    return {};
}

std::string signature_timestamp(std::string_view js)
{
    std::size_t best = std::string_view::npos;
    std::string value;
    for (std::string_view key : {"signatureTimestamp", "sts"})
    {
        std::size_t at = js.find(key);
        while (at != std::string_view::npos)
        {
            std::size_t pos = at + key.size();
            while (pos < js.size() && std::isspace(static_cast<unsigned char>(js[pos])))
                ++pos;
            // A JSON-shaped occurrence writes the key quoted: `"signatureTimestamp":20732`.
            if (pos < js.size() && js[pos] == '"')
                ++pos;
            while (pos < js.size() && std::isspace(static_cast<unsigned char>(js[pos])))
                ++pos;
            if (pos < js.size() && js[pos] == ':')
            {
                ++pos;
                while (pos < js.size() && std::isspace(static_cast<unsigned char>(js[pos])))
                    ++pos;
                const std::size_t start = pos;
                while (pos < js.size() && std::isdigit(static_cast<unsigned char>(js[pos])))
                    ++pos;
                if (pos - start >= 5 && (best == std::string_view::npos || at < best))
                {
                    best = at;
                    value = std::string(js.substr(start, 5));
                }
            }
            at = js.find(key, at + key.size());
        }
    }
    return value;
}

bool parse_suggestions(std::string_view body, std::vector<std::string> *out, std::size_t limit)
{
    if (out == nullptr)
        return false;
    out->clear();
    // A JSONP answer wraps the array in a call: keep from the first '[' to
    // the last ']'.
    const std::size_t open = body.find('[');
    const std::size_t close = body.rfind(']');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open)
        return false;
    const std::string_view json = body.substr(open, close - open + 1);
    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
        return false;
    yyjson_val *list = yyjson_arr_get(yyjson_doc_get_root(doc), 1);
    const bool ok = yyjson_is_arr(list);
    const std::size_t count = yyjson_arr_size(list);
    for (std::size_t i = 0; i < count && out->size() < limit; ++i)
    {
        yyjson_val *entry = yyjson_arr_get(list, i);
        if (yyjson_is_arr(entry))
            entry = yyjson_arr_get_first(entry);
        if (!yyjson_is_str(entry))
            continue;
        const char *text = yyjson_get_str(entry);
        if (text != nullptr && *text != '\0')
            out->emplace_back(text);
    }
    yyjson_doc_free(doc);
    return ok;
}

bool parse_reel_item(std::string_view json, FeedItem *first, std::string *sequence)
{
    if (first == nullptr || sequence == nullptr)
        return false;
    *first = FeedItem{};
    sequence->clear();
    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
        return false;
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *watch =
        yyjson_obj_get(yyjson_obj_get(root, "replacementEndpoint"), "reelWatchEndpoint");
    first->video_id = string_field(watch, "videoId");
    first->thumbnail_url = thumbnail_text(watch);
    yyjson_val *header = yyjson_obj_get(
        yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(root, "overlay"), "reelPlayerOverlayRenderer"),
                       "reelPlayerHeaderSupportedRenderers"),
        "reelPlayerHeaderRenderer");
    first->title = full_text(yyjson_obj_get(header, "reelTitleText"));
    first->author = full_text(yyjson_obj_get(header, "channelTitleText"));
    first->detail = full_text(yyjson_obj_get(header, "timestampText"));
    yyjson_val *next = yyjson_obj_get(root, "sequenceContinuation");
    if (yyjson_is_str(next))
        *sequence = yyjson_get_str(next);
    yyjson_doc_free(doc);
    return first->video_id.size() == 11;
}

bool parse_reel_sequence(std::string_view json, std::vector<FeedItem> *items,
                         std::string *continuation)
{
    if (items == nullptr || continuation == nullptr)
        return false;
    items->clear();
    continuation->clear();
    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
        return false;
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *entries = yyjson_obj_get(root, "entries");
    const std::size_t count = yyjson_arr_size(entries);
    for (std::size_t i = 0; i < count; ++i)
    {
        yyjson_val *watch = yyjson_obj_get(yyjson_obj_get(yyjson_arr_get(entries, i), "command"),
                                           "reelWatchEndpoint");
        FeedItem item;
        item.video_id = string_field(watch, "videoId");
        if (item.video_id.size() != 11)
            continue;
        item.thumbnail_url = thumbnail_text(watch);
        items->push_back(std::move(item));
    }
    yyjson_val *next = yyjson_obj_get(root, "continuation");
    if (yyjson_is_str(next))
        *continuation = yyjson_get_str(next);
    const bool ok = yyjson_is_arr(entries);
    yyjson_doc_free(doc);
    return ok;
}

bool parse_watch_state(std::string_view json, WatchState *state)
{
    if (state == nullptr)
        return false;
    *state = WatchState{};
    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
        return false;
    yyjson_val *root = yyjson_doc_get_root(doc);

    // The TV answer puts the row's buttons in transportControls; read them
    // there first (the page holds other copies, e.g. the description panel).
    yyjson_val *controls = yyjson_obj_get(root, "transportControls");
    yyjson_val *scope = controls != nullptr ? controls : root;
    yyjson_val *like = find_object(scope, "likeButtonRenderer");
    if (like != nullptr)
    {
        const std::string status = string_field(like, "likeStatus");
        state->liked = status == "LIKE";
        state->disliked = status == "DISLIKE";
        state->known = true;
    }
    yyjson_val *subscribe = find_object(scope, "subscribeButtonRenderer");
    if (subscribe != nullptr)
    {
        state->subscribed = yyjson_get_bool(yyjson_obj_get(subscribe, "subscribed"));
        state->known = true;
    }
    yyjson_val *owner = find_object(scope, "videoOwnerRenderer");
    if (owner != nullptr)
        state->avatar_url = thumbnail_text(owner);

    yyjson_val *buttons =
        yyjson_obj_get(yyjson_obj_get(controls, "transportControlsRenderer"), "buttons");
    const std::size_t count = yyjson_arr_size(buttons);
    for (std::size_t i = 0; i < count; ++i)
    {
        yyjson_val *entry = yyjson_arr_get(buttons, i);
        if (string_field(entry, "type") != "TRANSPORT_CONTROLS_BUTTON_TYPE_ADD_TO_PLAYLIST")
            continue;
        yyjson_val *button = find_object(entry, "buttonRenderer");
        const std::string icon = string_field(yyjson_obj_get(button, "icon"), "iconType");
        state->saved = icon == "BOOKMARK" || icon == "PLAYLIST_ADD_CHECK";
    }

    yyjson_val *panels = yyjson_obj_get(root, "engagementPanels");
    const std::size_t panel_count = yyjson_arr_size(panels);
    for (std::size_t i = 0; i < panel_count; ++i)
    {
        yyjson_val *panel =
            yyjson_obj_get(yyjson_arr_get(panels, i), "engagementPanelSectionListRenderer");
        if (string_field(panel, "panelIdentifier") != "comment-item-section")
            continue;
        yyjson_val *header =
            find_object(yyjson_obj_get(panel, "header"), "engagementPanelTitleHeaderRenderer");
        state->comments_count = full_text(yyjson_obj_get(header, "contextualInfo"));
        yyjson_val *reload =
            find_object(yyjson_obj_get(panel, "content"), "reloadContinuationData");
        state->comments_token = string_field(reload, "continuation");
    }
    yyjson_doc_free(doc);
    return state->known;
}

bool parse_comments(std::string_view json, CommentPage *page)
{
    if (page == nullptr)
        return false;
    *page = CommentPage{};
    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
    {
        page->error = "bad json";
        return false;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    yyjson_val *section =
        find_object(yyjson_obj_get(root, "continuationContents"), "itemSectionContinuation");
    yyjson_val *contents = yyjson_obj_get(section, "contents");
    const std::size_t count = yyjson_arr_size(contents);
    for (std::size_t i = 0; i < count; ++i)
    {
        yyjson_val *thread = yyjson_obj_get(yyjson_arr_get(contents, i), "commentThreadRenderer");
        yyjson_val *comment = yyjson_obj_get(yyjson_obj_get(thread, "comment"), "commentRenderer");
        if (comment == nullptr)
            continue;
        Comment item;
        item.author = full_text(yyjson_obj_get(comment, "authorText"));
        item.avatar_url = largest_thumbnail(
            yyjson_obj_get(yyjson_obj_get(comment, "authorThumbnail"), "thumbnails"));
        item.text = full_text(yyjson_obj_get(comment, "contentText"));
        item.age = full_text(yyjson_obj_get(comment, "publishedTimeText"));
        item.likes = full_text(yyjson_obj_get(comment, "voteCount"));
        yyjson_val *replies = yyjson_obj_get(comment, "replyCount");
        if (yyjson_is_int(replies) && yyjson_get_int(replies) > 0)
            item.replies = std::to_string(yyjson_get_int(replies));
        item.pinned = yyjson_obj_get(comment, "pinnedCommentBadge") != nullptr;
        if (item.text.empty() && item.author.empty())
            continue;
        page->items.push_back(std::move(item));
    }
    yyjson_val *next =
        find_object(yyjson_obj_get(section, "continuations"), "nextContinuationData");
    page->continuation = string_field(next, "continuation");
    const bool ok = section != nullptr;
    if (!ok)
        page->error = "no comments";
    yyjson_doc_free(doc);
    return ok;
}

bool parse_timedtext(std::string_view json, std::vector<Caption> *out)
{
    if (out == nullptr)
        return false;
    out->clear();
    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
        return false;
    yyjson_val *events = yyjson_obj_get(yyjson_doc_get_root(doc), "events");
    for (std::size_t i = 0, n = yyjson_arr_size(events); i < n; ++i)
    {
        yyjson_val *event = yyjson_arr_get(events, i);
        yyjson_val *segs = yyjson_obj_get(event, "segs");
        if (!yyjson_is_arr(segs))
            continue;
        Caption cue;
        for (std::size_t j = 0, m = yyjson_arr_size(segs); j < m; ++j)
            cue.text += string_field(yyjson_arr_get(segs, j), "utf8");
        // Auto captions send bare "\n" events between their lines.
        if (cue.text.find_first_not_of(" \n") == std::string::npos)
            continue;
        const double start = yyjson_get_num(yyjson_obj_get(event, "tStartMs"));
        const double length = yyjson_get_num(yyjson_obj_get(event, "dDurationMs"));
        cue.start_s = start / 1000.0;
        cue.end_s = (start + length) / 1000.0;
        out->push_back(std::move(cue));
    }
    const bool ok = yyjson_is_arr(events);
    yyjson_doc_free(doc);
    return ok;
}

std::string timedtext_json_url(std::string_view base)
{
    // The track's own fmt (srv3, vtt) is replaced by json3.
    std::string url(base);
    const std::size_t at = url.find("&fmt=");
    if (at != std::string::npos)
    {
        const std::size_t end = url.find('&', at + 1);
        url.erase(at, end == std::string::npos ? std::string::npos : end - at);
    }
    url += url.find('?') == std::string::npos ? "?fmt=json3" : "&fmt=json3";
    return url;
}

std::string reel_item_extra()
{
    // As the guide's Shorts entry carries it: no seed video.
    return "\"params\":\"CA8%3D\",\"playerParams\":\"8AEBuAQPkAcC\","
           "\"inputType\":\"REEL_WATCH_INPUT_TYPE_SEEDLESS\",\"disablePlayerResponse\":true";
}

std::string reel_sequence_extra(std::string_view sequence)
{
    return field_string("sequenceParams", sequence);
}

std::string suggestions_url(std::string_view query)
{
    std::string url = "https://suggestqueries.google.com/complete/search?client=firefox&ds=yt&q=";
    static const char kHex[] = "0123456789ABCDEF";
    for (const unsigned char c : query)
    {
        if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~')
        {
            url.push_back(static_cast<char>(c));
        }
        else
        {
            url.push_back('%');
            url.push_back(kHex[c >> 4]);
            url.push_back(kHex[c & 15]);
        }
    }
    return url;
}

static bool parse_player_response(std::string_view json, VideoInfo *info, PlayerDiagnostic &diag)
{
    diag.result = "invalid_json";
    if (info == nullptr)
        return false;
    *info = VideoInfo{};
    if (json.empty())
    {
        info->error = "bad json";
        return false;
    }

    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
    {
        info->error = "bad json";
        return false;
    }

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root))
    {
        info->error = "bad json";
        yyjson_doc_free(doc);
        return false;
    }

    yyjson_val *playability = yyjson_obj_get(root, "playabilityStatus");
    yyjson_val *status = yyjson_obj_get(playability, "status");
    const char *status_text = yyjson_is_str(status) ? yyjson_get_str(status) : nullptr;
    // Never log free-form server text, which can include private URLs and account details.
    diag.status = status_text ? "OTHER" : "MISSING";
    for (const char *known : {"OK", "LOGIN_REQUIRED", "UNPLAYABLE", "ERROR", "AGE_CHECK_REQUIRED",
                              "CONTENT_CHECK_REQUIRED", "LIVE_STREAM_OFFLINE"})
        if (status_text && std::strcmp(status_text, known) == 0)
            diag.status = known;
    if (status_text == nullptr || std::strcmp(status_text, "OK") != 0)
    {
        yyjson_val *reason = yyjson_obj_get(playability, "reason");
        info->error = yyjson_is_str(reason) ? yyjson_get_str(reason) : "unplayable";
        diag.result = "unavailable";
        if (!status_text)
            diag.result = "missing_status";
        else if (info->error.find("not a bot") != std::string::npos)
            diag.result = "verification_required";
        else if (info->error.find("confirm your age") != std::string::npos ||
                 std::strcmp(status_text, "AGE_CHECK_REQUIRED") == 0)
            diag.result = "age_check";
        else if (std::strcmp(status_text, "LOGIN_REQUIRED") == 0 ||
                 info->error.find("Sign in") != std::string::npos)
            diag.result = "login_required";
        else if (info->error.find("reload") != std::string::npos)
            diag.result = "reload_requested";
        yyjson_doc_free(doc);
        return false;
    }

    yyjson_val *details = yyjson_obj_get(root, "videoDetails");
    info->video_id = string_field(details, "videoId");
    info->title = string_field(details, "title");
    info->author = string_field(details, "author");
    info->channel_id = string_field(details, "channelId");
    info->description = string_field(details, "shortDescription");
    info->view_count = integer_field(details, "viewCount", 0);
    info->publish_date = string_field(
        yyjson_obj_get(yyjson_obj_get(root, "microformat"), "playerMicroformatRenderer"),
        "publishDate");
    info->length_s = number_field(details, "lengthSeconds", 0.0);
    yyjson_val *live = yyjson_obj_get(details, "isLiveContent");
    info->live = yyjson_is_bool(live) && yyjson_get_bool(live);

    yyjson_val *streaming = yyjson_obj_get(root, "streamingData");
    yyjson_val *adaptive = yyjson_obj_get(streaming, "adaptiveFormats");
    yyjson_val *formats = yyjson_obj_get(streaming, "formats");
    yyjson_val *raw = yyjson_is_arr(adaptive) ? adaptive : formats;

    // The census counts the raw entries before read_format drops anything: an
    // answer whose adaptive entries carry neither url nor cipher, with only
    // streamingData.serverAbrStreamingUrl to offer, is the SABR-only shape of
    // yt-dlp issue #12482 and has to be nameable.
    const std::size_t adaptive_count = yyjson_is_arr(adaptive) ? yyjson_arr_size(adaptive) : 0;
    const std::size_t formats_count = yyjson_is_arr(formats) ? yyjson_arr_size(formats) : 0;
    const std::size_t count = yyjson_arr_size(raw);
    std::size_t with_url = 0;
    std::size_t with_cipher = 0;
    std::size_t drm = 0;
    for (std::size_t index = 0; index < count; ++index)
    {
        yyjson_val *entry = yyjson_arr_get(raw, index);
        if (!yyjson_is_obj(entry))
            continue;
        if (!string_field(entry, "url").empty())
            ++with_url;
        if (!string_field(entry, "signatureCipher").empty() ||
            !string_field(entry, "cipher").empty())
            ++with_cipher;
        if (yyjson_obj_get(entry, "drmFamilies") != nullptr ||
            yyjson_obj_get(entry, "drmParams") != nullptr)
            ++drm;
    }
    const std::string sabr_url = string_field(streaming, "serverAbrStreamingUrl");
    // The source array is named: answers carry adaptiveFormats normally and
    // `formats` for the legacy/progressive shape, and the label is what the
    // log and the SABR failure text read.
    const std::string source = yyjson_is_arr(adaptive)
                                   ? std::to_string(adaptive_count) + " adaptive"
                                   : std::to_string(formats_count) + " formats";
    info->census = source + ", " + std::to_string(with_url) + " with url, " +
                   std::to_string(with_cipher) + " with cipher, " + std::to_string(drm) +
                   " drm, sabr-url " + (sabr_url.empty() ? "absent" : "present");

    info->formats.reserve(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        Format format;
        if (read_format(yyjson_arr_get(raw, index), &format))
            info->formats.push_back(std::move(format));
    }

    // No usable format, and either the answer names the SABR endpoint or its
    // adaptive entries carry no url/cipher: SABR-only. A format read_format
    // still rejected (a cipher without its signature) is not SABR.
    info->sabr_only =
        info->formats.empty() &&
        (!sabr_url.empty() || (adaptive_count > 0 && with_url == 0 && with_cipher == 0));
    if (info->formats.empty())
    {
        const std::size_t keep = json.size() < kMaxRawBody ? json.size() : kMaxRawBody;
        info->raw_body.assign(json.data(), keep);
    }

    // The caption tracks (captions.playerCaptionsTracklistRenderer).
    yyjson_val *tracks = yyjson_obj_get(
        yyjson_obj_get(yyjson_obj_get(root, "captions"), "playerCaptionsTracklistRenderer"),
        "captionTracks");
    for (std::size_t i = 0, n = yyjson_arr_size(tracks); i < n; ++i)
    {
        yyjson_val *track = yyjson_arr_get(tracks, i);
        CaptionTrack caption;
        caption.url = absolute_url(string_field(track, "baseUrl"));
        caption.language = string_field(track, "languageCode");
        caption.name = full_text(yyjson_obj_get(track, "name"));
        caption.automatic = string_field(track, "kind") == "asr";
        if (caption.name.empty())
            caption.name = caption.language;
        if (!caption.url.empty())
            info->captions.push_back(std::move(caption));
    }

    // The player JS a ciphered format needs. Answers name it directly
    // (assets.js); a few only publish the hash, from which the TV player's
    // fixed path is built.
    yyjson_val *assets = yyjson_obj_get(root, "assets");
    info->player_js_url = string_field(assets, "js");
    if (info->player_js_url.empty())
    {
        const std::string hash = string_field(assets, "jsUrlHash");
        if (!hash.empty())
            info->player_js_url = tv_player_js_url(hash);
    }

    diag.result = info->formats.empty() ? "no_formats" : "formats";
    yyjson_doc_free(doc);
    return true;
}

bool parse_video_info(std::string_view json, VideoInfo *info)
{
    PlayerDiagnostic diag;
    return parse_player_response(json, info, diag);
}

// ---- the client -----------------------------------------------------------------------------

struct InnerTube::Impl
{
    // One POST attempt. `transport_ok` is false when the request never
    // completed (`error` then carries the reason); `http_ok` when the status
    // is 2xx.
    struct Attempt
    {
        const Client *client = nullptr;
        // The name the error text uses; "WEB signed out" for the token-less
        // fallback attempt, otherwise the client's name.
        std::string label;
        long status = 0;
        const char *peer_family = "unknown";
        bool transport_ok = false;
        bool http_ok = false;
        std::string error; // transport failure text
        std::string body;
    };

    std::string access_token;
    std::string visitor_data;
    std::string region = "US"; // InnerTube's "gl": the content region
    bool restricted = false;   // YouTube's restricted (safety) mode
    std::string client_name = kWebClientName;
    std::string client_version = kWebClientVersion;
    long timeout_s = 20;
    long status = 0;
    std::string error;
    // The signature timestamp of the player JS, cached by JS URL so each JS is
    // downloaded at most once per process; `sts` is the value in use (empty
    // until one extraction succeeds, then simply left out of the payload).
    std::vector<std::pair<std::string, std::string>> sts_cache;
    std::string sts;
    // The player JS of the build YouTube serves now, for answers that do not
    // name theirs (none has since 2026-12), and when to look it up again.
    std::string current_player_js;
    std::chrono::steady_clock::time_point next_player_lookup{};

    // The player request body: the videoId and the playback context every
    // client sends, plus the signature timestamp once it is known. Built per
    // client so an sts read from the first answer already reaches the rest of
    // the chain.
    std::string player_extra(const std::string &video_id) const
    {
        std::string out = field_string("videoId", video_id);
        out += ",\"playbackContext\":{\"contentPlaybackContext\":{\"html5Preference\":";
        out += "\"HTML5_PREF_WANTS\"";
        if (!sts.empty())
        {
            out += ",\"signatureTimestamp\":";
            out += sts;
        }
        out += "}}";
        return out;
    }

    // The signature timestamp the answer's player JS carries, read through the
    // same http layer the descrambler uses. Every failure - no URL, transport
    // error, no match - is silent: the payload simply omits sts, as yt-dlp
    // tolerates.
    void ensure_sts(const std::string &player_js_url)
    {
        if (player_js_url.empty())
            return;
        for (const std::pair<std::string, std::string> &entry : sts_cache)
        {
            if (entry.first == player_js_url)
            {
                if (!entry.second.empty())
                    sts = entry.second;
                return;
            }
        }

        http::Request request;
        request.url = player_js_url;
        request.headers = {{"User-Agent", kTvUserAgent}};
        request.timeout_s = timeout_s;
        request.max_bytes = kMaxPlayerJsBytes;
        const http::Response response = http::perform(request);
        const std::string value = response.error.empty() && response.http_ok()
                                      ? signature_timestamp(response.body)
                                      : std::string();
        sts_cache.emplace_back(player_js_url, value);
        if (!value.empty())
            sts = value;
    }

    // Runs before a signed-in TV request: without the timestamp YouTube answers
    // "The page needs to be reloaded", and the ciphered URLs it does hand out
    // belong to the build that timestamp names. A failure is logged and the
    // request goes out as before.
    void ensure_current_player()
    {
        const auto now = std::chrono::steady_clock::now();
        if (now >= next_player_lookup)
        {
            next_player_lookup = now + kPlayerRetry;
            const http::Response response =
                http::get(kIframeApiUrl, {{"User-Agent", kTvUserAgent}}, timeout_s);
            const std::string url = response.error.empty() && response.http_ok()
                                        ? current_player_js_url(response.body)
                                        : std::string();
            if (!url.empty())
            {
                // A transport failure must not stay cached as "no timestamp".
                std::erase_if(sts_cache, [&url](const auto &entry)
                              { return entry.first == url && entry.second.empty(); });
                current_player_js = url;
                ensure_sts(url);
                if (std::any_of(sts_cache.begin(), sts_cache.end(), [&url](const auto &entry)
                                { return entry.first == url && !entry.second.empty(); }))
                    next_player_lookup = now + kPlayerLifetime;
            }
            log::line("player: current build http=%ld found=%d sts=%s", response.status,
                      url.empty() ? 0 : 1, sts.empty() ? "none" : sts.c_str());
        }
        else
            ensure_sts(current_player_js);
    }

    // The client the auth state selects: third-party OAuth only gets content
    // from the TV client, while signed out only WEB answers.
    const Client &selected_client()
    {
        const Client &client = access_token.empty() ? kWebClient : kTvClient;
        client_name = client.name;
        client_version = client.version;
        return client;
    }

    std::string payload(const std::string &extra, const Client &client) const
    {
        std::string out;
        out.reserve(512);
        out += "{\"context\":{\"client\":{\"clientName\":\"";
        out += client.name;
        out += "\",\"clientVersion\":\"";
        out += client.version;
        // The words stay English (the parser reads "views", "ago"); the region
        // decides what is recommended and trending.
        out += "\",\"hl\":\"en\",\"gl\":";
        append_json_string(out, region);
        if (client.extra != nullptr && *client.extra != '\0')
        {
            out += ',';
            out += client.extra;
        }
        if (client.ua_in_context)
        {
            out += ",\"userAgent\":";
            append_json_string(out, client.ua);
        }
        if (!visitor_data.empty())
        {
            out += ",\"visitorData\":";
            append_json_string(out, visitor_data);
        }
        out += '}';
        // Restricted mode: YouTube's safety flag, and no request to skip the
        // checks for mature or flagged content.
        if (restricted)
            out += ",\"user\":{\"enableSafetyMode\":true}},\"contentCheckOk\":false,"
                   "\"racyCheckOk\":false";
        else
            out += "},\"contentCheckOk\":true,\"racyCheckOk\":true";
        if (!extra.empty())
        {
            out += ',';
            out += extra;
        }
        out += '}';
        return out;
    }

    static std::string endpoint_url(const char *endpoint)
    {
        std::string out = kBaseUrl;
        out += endpoint;
        out += kApiKey;
        return out;
    }

    void remember_visitor(const std::string &body)
    {
        if (body.empty())
            return;
        yyjson_doc *doc = yyjson_read(body.data(), body.size(), 0);
        if (doc == nullptr)
            return;
        yyjson_val *root = yyjson_doc_get_root(doc);
        yyjson_val *context = yyjson_obj_get(root, "responseContext");
        yyjson_val *visitor = yyjson_obj_get(context, "visitorData");
        if (yyjson_is_str(visitor))
        {
            const char *text = yyjson_get_str(visitor);
            if (text != nullptr && *text != '\0')
                visitor_data = text;
        }
        yyjson_doc_free(doc);
    }

    // One POST with one client; it never retries. The returned attempt and
    // `status` describe what the client answered. The Bearer token goes only
    // to the clients that accept it (`client.bearer`, the TV family): YouTube
    // refuses it on WEB, and VISIONOS needs none. `signed_out` drops it too,
    // which is what the signed-out WEB fallback needs.
    Attempt post_once(const char *endpoint, const std::string &extra, const Client &client,
                      bool signed_out = false)
    {
        Attempt attempt;
        attempt.client = &client;
        attempt.label = signed_out ? "WEB signed out" : client.name;

        std::vector<http::Header> headers;
        headers.push_back(http::Header{"Content-Type", "application/json"});
        headers.push_back(http::Header{"User-Agent", client.ua});
        headers.push_back(http::Header{"Cookie", kConsentCookie});
        headers.push_back(http::Header{"X-YouTube-Client-Name", client.id});
        headers.push_back(http::Header{"X-YouTube-Client-Version", client.version});
        headers.push_back(http::Header{"Origin", "https://www.youtube.com"});
        if (!visitor_data.empty())
            headers.push_back(http::Header{"X-Goog-Visitor-Id", visitor_data});
        if (!access_token.empty() && !signed_out && client.bearer)
            headers.push_back(http::Header{"Authorization", "Bearer " + access_token});

        http::Response response =
            http::post_json(endpoint_url(endpoint), headers, payload(extra, client), timeout_s);
        status = response.status;
        attempt.status = response.status;
        attempt.peer_family = response.peer_family;
        if (!response.error.empty())
        {
            error = response.error;
            attempt.error = response.error;
            return attempt;
        }

        attempt.transport_ok = true;
        attempt.body = std::move(response.body);
        remember_visitor(attempt.body);
        attempt.http_ok = response.status >= 200 && response.status < 300;
        if (!attempt.http_ok)
            error = "http " + std::to_string(response.status) + " (" + attempt.label + ")";
        return attempt;
    }

    // The statuses that drop a TV answer to the WEB client.
    static bool fallback_status(long value)
    {
        return value == 400 || value == 401 || value == 403 || value == 410;
    }

    void log_line(const char *endpoint, const std::string &target, const Attempt &attempt,
                  std::size_t items) const
    {
        log::line("innertube: %s %s client=%s status=%ld items=%zu", endpoint, target.c_str(),
                  attempt.client->name, attempt.status, items);
    }

    // The text one attempt contributes to the accumulated error: the client
    // that was refused for an HTTP failure, the transport text otherwise, and
    // the parse error of a 2xx answer that carried no usable data.
    static std::string attempt_reason(const Attempt &attempt, const std::string &parse_error)
    {
        if (!attempt.transport_ok)
            return attempt.error;
        if (!attempt.http_ok)
            return "http " + std::to_string(attempt.status) + " (" + attempt.label + ")";
        return parse_error;
    }

    // "http 400 (TVHTML5), http 400 (WEB signed out)": every failed attempt in
    // order, so the UI names each client that refused. An attempt with nothing
    // to say (a 2xx answer that simply carried no items) is left out.
    static void join_reasons(const std::vector<std::string> &reasons, std::string *out)
    {
        out->clear();
        for (const std::string &reason : reasons)
        {
            if (reason.empty())
                continue;
            if (!out->empty())
                *out += ", ";
            *out += reason;
        }
    }

    // One browse/search/next call: the client the auth state selects, then -
    // only when that was the TV client and it refused the request (400/401/
    // 403/410) or answered without items - exactly one retry as WEB.
    bool feed_call(const char *endpoint, const std::string &extra, const std::string &target,
                   FeedPage *page)
    {
        const Client &primary = selected_client();
        const bool signed_in_client = std::strcmp(primary.name, kWebClientName) != 0;

        Attempt attempt = post_once(endpoint, extra, primary);
        // The raw first page of Home and Subscriptions, beside the log, so the
        // shelf structure the live service sends can be read over FTP.
        if (target == "FEwhat_to_watch")
            log::dump("home.json", attempt.body);
        else if (target == "continuation")
            log::dump("more.json", attempt.body);
        else if (std::strcmp(endpoint, "next") == 0)
            log::dump("next.json", attempt.body);
        else if (target == "FEsubscriptions")
            log::dump("subscriptions.json", attempt.body);
        bool parsed = attempt.http_ok && parse_feed_page(attempt.body, page);
        if (parsed && std::strcmp(endpoint, "next") == 0)
            parse_watch_state(attempt.body, &page->watch);
        log_line(endpoint, target, attempt, page->items.size());

        if (attempt.transport_ok && attempt.http_ok && parsed &&
            (!signed_in_client || !page->items.empty()))
        {
            error = page->error;
            return true;
        }

        std::vector<std::string> reasons;
        reasons.push_back(attempt_reason(attempt, page->error));
        // A 401 on an authenticated attempt is the server rejecting the
        // account token, not a stale client version: never paper over it with
        // the signed-out WEB answer (an empty feed the player would read as
        // "no subscriptions"). Surface it so the caller can refresh the token
        // or sign out.
        if (signed_in_client && attempt.status == 401)
        {
            join_reasons(reasons, &error);
            return false;
        }
        if (!signed_in_client || !attempt.transport_ok ||
            !(attempt.http_ok || fallback_status(attempt.status)))
        {
            join_reasons(reasons, &error);
            return false;
        }

        // The signed-out WEB client is what serves the fallback content, so the
        // Bearer header is dropped for this attempt (YouTube answers 400 to it).
        client_name = kWebClientName;
        client_version = kWebClientVersion;
        Attempt retry = post_once(endpoint, extra, kWebClient, /*signed_out=*/true);
        parsed = retry.http_ok && parse_feed_page(retry.body, page);
        log_line(endpoint, target, retry, page->items.size());
        if (retry.transport_ok && retry.http_ok && parsed)
        {
            error = page->error;
            return true;
        }
        reasons.push_back(attempt_reason(retry, page->error));
        join_reasons(reasons, &error);
        return false;
    }

    // The same rule for a channel page (header + tabs + the selected tab's
    // videos): its items are the videos the walker read, so a TV answer that
    // parses to zero of them also falls back to WEB.
    bool channel_call(const std::string &extra, const std::string &target, ChannelPage *page)
    {
        const Client &primary = selected_client();
        const bool signed_in_client = std::strcmp(primary.name, kWebClientName) != 0;

        Attempt attempt = post_once("browse", extra, primary);
        bool parsed = attempt.http_ok && parse_channel_page(attempt.body, page);
        log_line("browse", target, attempt, page->items.size());

        if (attempt.transport_ok && attempt.http_ok && parsed &&
            (!signed_in_client || !page->items.empty()))
        {
            error = page->error;
            return true;
        }

        std::vector<std::string> reasons;
        reasons.push_back(attempt_reason(attempt, page->error));
        // As in feed_call: a 401 on an authenticated attempt rejects the
        // token and reaches the caller; only a stale client drops the page to
        // the signed-out WEB client below.
        if (signed_in_client && attempt.status == 401)
        {
            join_reasons(reasons, &error);
            return false;
        }
        if (!signed_in_client || !attempt.transport_ok ||
            !(attempt.http_ok || fallback_status(attempt.status)))
        {
            join_reasons(reasons, &error);
            return false;
        }

        // As with a feed: the fallback is the signed-out WEB client, so no
        // Bearer header.
        client_name = kWebClientName;
        client_version = kWebClientVersion;
        Attempt retry = post_once("browse", extra, kWebClient, /*signed_out=*/true);
        parsed = retry.http_ok && parse_channel_page(retry.body, page);
        log_line("browse", target, retry, page->items.size());
        if (retry.transport_ok && retry.http_ok && parsed)
        {
            error = page->error;
            return true;
        }
        reasons.push_back(attempt_reason(retry, page->error));
        join_reasons(reasons, &error);
        return false;
    }
};

InnerTube::InnerTube() : impl_(std::make_unique<Impl>())
{
}

InnerTube::~InnerTube() = default;

void InnerTube::set_access_token(std::string token)
{
    impl_->access_token = std::move(token);
}

bool InnerTube::signed_in() const
{
    return !impl_->access_token.empty();
}

void InnerTube::set_content(std::string region, bool restricted)
{
    impl_->region = region.size() == 2 ? std::move(region) : std::string("US");
    impl_->restricted = restricted;
}

void InnerTube::set_timeout(long seconds)
{
    impl_->timeout_s = seconds;
}

bool InnerTube::browse(FeedPage *page, const std::string &browse_id, const std::string &params,
                       const std::string &continuation)
{
    if (page == nullptr)
        return false;
    *page = FeedPage{};
    const bool fresh = continuation.empty();
    std::string extra =
        fresh ? field_string("browseId", browse_id) : field_string("continuation", continuation);
    if (fresh && !params.empty())
        extra += "," + field_string("params", params);
    const bool parsed = impl_->feed_call("browse", extra, fresh ? browse_id : "continuation", page);
    if (!parsed)
        page->error = impl_->error;
    return parsed;
}

bool InnerTube::act(const char *endpoint, const std::string &extra, std::string *error)
{
    if (impl_->access_token.empty())
    {
        if (error != nullptr)
            *error = "Sign in first";
        return false;
    }
    const auto attempt = impl_->post_once(endpoint, extra, impl_->selected_client());
    impl_->status = attempt.status;
    log::line("innertube: %s status=%ld", endpoint, attempt.status);
    if (attempt.http_ok)
        return true;
    if (error != nullptr)
        *error = attempt.transport_ok
                     ? "YouTube refused it (http " + std::to_string(attempt.status) + ")"
                     : attempt.error;
    return false;
}

std::string target_extra(std::string_view video_id)
{
    return "\"target\":{" + field_string("videoId", video_id) + "}";
}

std::string channels_extra(std::string_view channel_id)
{
    std::string out = "\"channelIds\":[";
    append_json_string(out, channel_id);
    out += "]";
    return out;
}

std::string watch_later_extra(std::string_view video_id, bool add)
{
    std::string out = field_string("playlistId", "WL") + ",\"actions\":[{";
    out += add ? field_string("addedVideoId", video_id) + ",\"action\":\"ACTION_ADD_VIDEO\""
               : field_string("removedVideoId", video_id) +
                     ",\"action\":\"ACTION_REMOVE_VIDEO_BY_VIDEO_ID\"";
    out += "}]";
    return out;
}

bool InnerTube::raw(const char *endpoint, const std::string &extra, std::string *body)
{
    if (body == nullptr)
        return false;
    const auto attempt = impl_->post_once(endpoint, extra, impl_->selected_client());
    *body = attempt.body;
    log::line("innertube: raw %s client=%s status=%ld bytes=%zu", endpoint, attempt.client->name,
              attempt.status, attempt.body.size());
    return attempt.http_ok;
}

std::string browse_extra(const char *browse_id)
{
    return field_string("browseId", browse_id);
}

bool InnerTube::home(FeedPage *page, const std::string &continuation)
{
    if (page == nullptr)
        return false;
    *page = FeedPage{};
    const bool fresh = continuation.empty();
    const std::string extra = fresh ? field_string("browseId", "FEwhat_to_watch")
                                    : field_string("continuation", continuation);
    const std::string target = fresh ? "FEwhat_to_watch" : "continuation";
    const bool parsed = impl_->feed_call("browse", extra, target, page);
    if (!parsed)
        page->error = impl_->error;
    return parsed;
}

bool InnerTube::subscriptions(FeedPage *page, const std::string &continuation,
                              const std::string &params)
{
    if (page == nullptr)
        return false;
    *page = FeedPage{};
    const bool fresh = continuation.empty();
    std::string extra = fresh ? field_string("browseId", "FEsubscriptions")
                              : field_string("continuation", continuation);
    // One channel's uploads: the params its navigation entry carries.
    if (fresh && !params.empty())
        extra += "," + field_string("params", params);
    const bool parsed =
        impl_->feed_call("browse", extra, fresh ? "FEsubscriptions" : "continuation", page);
    if (!parsed)
        page->error = impl_->error;
    return parsed;
}

bool InnerTube::search(const std::string &query, FeedPage *page, const std::string &continuation)
{
    if (page == nullptr)
        return false;
    *page = FeedPage{};
    std::string extra;
    std::string target;
    if (continuation.empty())
    {
        extra = field_string("query", query);
        target = query;
    }
    else
    {
        extra = field_string("continuation", continuation);
        target = "continuation";
    }
    const bool parsed = impl_->feed_call("search", extra, target, page);
    if (!parsed)
        page->error = impl_->error;
    return parsed;
}

int InnerTube::player_client_count()
{
    return static_cast<int>(std::size(kPlayerClients));
}

bool InnerTube::player_variants(const std::string &video_id, std::vector<VideoInfo> *out,
                                std::string *error)
{
    return player_variants(video_id, out, error, -1);
}

bool InnerTube::player_variants(const std::string &video_id, std::vector<VideoInfo> *out,
                                std::string *error, int only_client, const char **name,
                                PlayerDiagnostic *diagnostic)
{
    if (out == nullptr)
        return false;
    out->clear();
    if (error != nullptr)
        error->clear();

    // Walk every maintained client: one may be refused while another answers,
    // and a stream URL one client hands out can be refused by googlevideo (403)
    // while another client's URL for the same video plays, so every answer is
    // kept. A sign-in gate from one client must still allow the rest of the
    // chain to answer, including clients with different content restrictions.
    std::string chain;
    std::string first_reason;
    std::string last_reason;
    std::string last_client;
    bool any = false;
    bool agree = true;
    bool needs_login = false;

    for (const Client &client : kPlayerClients)
    {
        if (only_client >= 0 && &client - kPlayerClients != only_client)
            continue;
        if (name)
            *name = client.name;
        const bool account = client.bearer && !impl_->access_token.empty();
        if (account)
            impl_->ensure_current_player();
        PlayerDiagnostic diag;
        diag.account_request = account;
        diag.has_visitor = !impl_->visitor_data.empty();
        Impl::Attempt attempt = impl_->post_once("player", impl_->player_extra(video_id), client);
        diag.peer_family = attempt.peer_family;

        std::string reason;
        bool answered = false;
        if (!attempt.transport_ok)
        {
            reason = attempt.error;
            diag.result = "network";
            if (reason.find("resolve") != std::string::npos)
                diag.result = "dns";
            else if (reason.find("timeout") != std::string::npos ||
                     reason.find("timed out") != std::string::npos)
                diag.result = "timeout";
            else if (reason.find("certificate") != std::string::npos ||
                     reason.find("TLS") != std::string::npos)
                diag.result = "tls";
        }
        else if (!attempt.http_ok)
        {
            reason = "http " + std::to_string(attempt.status);
            diag.result = "http_error";
        }
        else
        {
            VideoInfo candidate;
            if (parse_player_response(attempt.body, &candidate, diag))
            {
                candidate.client = client.name;
                if (account && candidate.player_js_url.empty())
                    candidate.player_js_url = impl_->current_player_js;
                // The first answer names the player JS; its signature
                // timestamp then rides every later request of the chain.
                impl_->ensure_sts(candidate.player_js_url);
                answered = true;
                reason = "ok";
                out->push_back(std::move(candidate));
            }
            else
                reason = candidate.error;
        }

        if (!chain.empty())
            chain += "; ";
        chain += client.name;
        chain += " -> ";
        chain += diag.result;
        if (diagnostic)
            *diagnostic = diag;

        if (answered)
            continue;

        if (reason.find("not a bot") != std::string::npos ||
            reason.find("LOGIN_REQUIRED") != std::string::npos ||
            reason.find("Sign in") != std::string::npos)
        {
            needs_login = true;
        }

        if (!any)
        {
            first_reason = reason;
            any = true;
        }
        else if (reason != first_reason)
            agree = false;
        last_reason = reason;
        last_client = client.name;
    }

    // Every client agreeing is one reason; otherwise the last one is named so
    // the UI can say which client it came from. Service asks one client at a
    // time and logs the final reason once per song.
    if (only_client < 0)
        log::line("player: %s", chain.c_str());
    if (!out->empty())
    {
        impl_->error.clear();
        return true;
    }
    impl_->error = needs_login ? "login_required"
                   : agree     ? last_reason
                               : last_reason + " (" + last_client + ")";
    if (error != nullptr)
        *error = impl_->error;
    return false;
}

// The first client that answered, for the callers that only need one stream.
bool InnerTube::player(const std::string &video_id, VideoInfo *info)
{
    if (info == nullptr)
        return false;
    *info = VideoInfo{};

    std::vector<VideoInfo> variants;
    std::string error;
    if (!player_variants(video_id, &variants, &error))
    {
        info->error = error.empty() ? impl_->error : error;
        return false;
    }
    *info = std::move(variants.front());
    return true;
}

bool InnerTube::related(const std::string &video_id, FeedPage *page)
{
    if (page == nullptr)
        return false;
    *page = FeedPage{};
    const std::string extra = field_string("videoId", video_id);
    const bool parsed = impl_->feed_call("next", extra, video_id, page);
    if (!parsed)
        page->error = impl_->error;
    return parsed;
}

bool InnerTube::comments(const std::string &token, CommentPage *page)
{
    if (page == nullptr)
        return false;
    *page = CommentPage{};
    std::string body;
    const bool ok = raw("next", field_string("continuation", token), &body);
    if (!ok)
    {
        page->error = impl_->error.empty() ? "comments did not load" : impl_->error;
        return false;
    }
    const bool parsed = parse_comments(body, page);
    log::line("innertube: comments %zu more=%d", page->items.size(),
              page->continuation.empty() ? 0 : 1);
    return parsed;
}

bool InnerTube::channel_page(const std::string &channel_id, ChannelPage *page)
{
    if (page == nullptr)
        return false;
    *page = ChannelPage{};
    const std::string extra = field_string("browseId", channel_id);
    const bool parsed = impl_->channel_call(extra, channel_id, page);
    if (!parsed)
        page->error = impl_->error;
    page->channel.channel_id = channel_id;
    return parsed;
}

bool InnerTube::channel_tab(const std::string &channel_id, const std::string &params,
                            FeedPage *page)
{
    if (page == nullptr)
        return false;
    *page = FeedPage{};
    std::string extra = field_string("browseId", channel_id);
    extra += ',';
    extra += field_string("params", params);
    const bool parsed = impl_->feed_call("browse", extra, params, page);
    if (!parsed)
        page->error = impl_->error;
    return parsed;
}

long InnerTube::last_status() const
{
    return impl_->status;
}

const std::string &InnerTube::last_error() const
{
    return impl_->error;
}

} // namespace yt
