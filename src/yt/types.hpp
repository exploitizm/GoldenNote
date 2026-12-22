// youtube-tv - Shared data types of the YouTube layer.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The yt/ directory is plain C++20 with no PS5, OpenGL or kit dependency, so
// the same code runs in the console build, in the PC snapshot build and in
// the host unit tests.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace yt
{

// Media URLs from YouTube sometimes arrive protocol-relative ("//yt3.ggpht.com/
// ..."), which a plain libcurl request cannot open: give them a scheme.
std::string absolute_url(std::string_view url);

// Codec of one entry of streamingData (video formats and audio formats share
// the list, as YouTube's DASH response mixes them).
enum class Codec : std::uint8_t
{
    unknown,
    avc,  // video/mp4; codecs="avc1...."
    vp9,  // video/webm; codecs="vp9"
    av1,  // video/mp4; codecs="av01...."
    aac,  // audio/mp4; codecs="mp4a.40.2"
    opus, // audio/webm; codecs="opus"
};

bool is_video_codec(Codec codec);
bool is_audio_codec(Codec codec);
// "AVC", "VP9", "AV1", "AAC", "Opus", "?" - for the log.
const char *codec_label(Codec codec);

struct Format
{
    int itag = 0;
    std::string url;
    Codec codec = Codec::unknown;
    int width = 0;
    int height = 0;
    double fps = 0.0;
    long long bitrate = 0;
    long long content_length = 0;
    int sample_rate = 0;
    // More than 8 bits per sample (VP9 Profile 2, "vp09.02..."; HDR). The
    // console decoder's 10-bit path outputs P010, which the player does not
    // take yet, so hardware mode leaves these formats out.
    bool high_bit_depth = false;
    // A format gated behind the player's signature arrives as signatureCipher
    // (older answers: cipher) - the unsigned base URL plus the scrambled
    // signature and the query parameter it belongs to. `url` then carries the
    // same base URL so stream selection still sees an ordinary candidate, and
    // `ciphered` marks it: yt::Descrambler has to turn s/sp into the playable
    // URL before it is opened.
    std::string cipher_url;
    std::string cipher_s;
    std::string cipher_sp;
    bool ciphered = false;
    // Audio of a video with several languages (dubbed tracks): each stream
    // names its track (audioTrack.id "en-US.4", displayName "English
    // original"), and the video's own language is marked as the default.
    std::string audio_track;
    std::string audio_track_name;
    bool audio_default = false;
    // The volume-compressed copy YouTube adds of some audio (isDrc).
    bool audio_drc = false;
};

// One caption track the player answer lists.
struct CaptionTrack
{
    std::string url;      // timedtext baseUrl
    std::string language; // "en"
    std::string name;     // "English (auto-generated)"
    bool automatic = false;
};

// One caption cue.
struct Caption
{
    double start_s = 0.0;
    double end_s = 0.0;
    std::string text; // may hold line breaks
};

struct VideoInfo
{
    std::string video_id;
    std::string title;
    std::string author;
    std::string channel_id;  // "UC..."
    std::string description; // the uploader's text, as published
    long long view_count = 0;
    std::string publish_date; // "2015-06-08" (microformat), empty when absent
    std::vector<CaptionTrack> captions;
    double length_s = 0.0;
    bool live = false;
    std::vector<Format> formats;
    // The InnerTube client that answered, filled by player_variants(): the
    // log names it once this client's stream is the one playing.
    std::string client;
    // The player JS this answer's ciphers need (assets.js, or built from
    // assets.jsUrlHash). Empty when the answer carries neither.
    std::string player_js_url;
    // A compact census of the raw streamingData entries ("18 adaptive, 0 with
    // url, 0 with cipher, 0 drm, sabr-url present"): counting before any format
    // is dropped makes a SABR-only answer conclusive. Filled whether or not a
    // format was usable.
    std::string census;
    // True when the answer offered no usable format and looks SABR-only:
    // streamingData.serverAbrStreamingUrl is present, or raw adaptive entries
    // carry neither url nor cipher (yt-dlp issue #12482).
    bool sabr_only = false;
    // The untouched answer body, kept only when nothing was usable, capped at
    // 1 MiB, so a SABR-only failure can be reproduced on the console.
    std::string raw_body;
    std::string error; // empty means the response was usable

    bool ok() const
    {
        return error.empty();
    }
};

struct FeedItem
{
    std::string video_id;
    std::string title;
    std::string author;
    std::string thumbnail_url;
    double length_s = 0.0;
    bool live = false;
    // "832K views - 9 days ago" as published; empty when the answer has none.
    std::string detail;
    // How much of it the account has watched, 0..1; negative when unknown.
    float progress = -1.0f;
    // What the thumbnail shows instead of a duration ("Mix"); empty for none.
    std::string label;
    // Set when the item is a channel, not a video (search answers): the
    // "UC..." id, the title its name, the author its subscriber line, the
    // thumbnail its avatar. video_id stays empty.
    std::string channel_id;
    // Set when the item opens a page instead of playing (a Library card, a
    // playlist): the browse id ("FEhistory", "VLPL...") and its params.
    std::string browse_id;
    std::string browse_params;
    // A Library card (a coloured plate with a title, no picture): its
    // gradient, left to right, as 0xRRGGBB.
    bool card = false;
    std::uint32_t card_left = 0;
    std::uint32_t card_right = 0;
    // On a shelf's last item only: the token that asks for the shelf's next
    // tiles (Service::request_row); empty when the row has no more.
    std::string row_more;
    // The title of the shelf the answer put it under ("Recommended", "Music");
    // empty for a flat list. Consecutive items with the same title are a shelf.
    std::string shelf;
};

// A channel as search answers with it (avatar, name, subscriber line).
struct ChannelItem
{
    std::string channel_id; // "UC..." for /browse
    std::string name;
    std::string thumbnail_url;
    std::string subscribers; // "1.2M subscribers", as published
};

// One tab of a channel page ("Home", "Videos", "Live", "Playlists", ...).
// The list comes from the channel's own header response; the params string is
// what a browse request needs to switch to it.
struct ChannelTab
{
    std::string title;
    std::string params;
    bool selected = false; // the tab the first response already answered with
};

// A channel page: header, its tabs and the videos of the selected tab.
struct ChannelPage
{
    ChannelItem channel;
    std::vector<ChannelTab> tabs;
    std::vector<FeedItem> items;
    std::string continuation;
    std::string error;
    bool ok() const
    {
        return error.empty();
    }
};

// One entry of a feed's own navigation (the TV Subscriptions page lists
// "All" and then each subscribed channel): the title, its avatar, the
// browse params that filter the feed to it. A section entry ("A-Z") only
// heads the entries after it.
struct FeedNavEntry
{
    std::string title;
    std::string thumbnail_url; // empty for "All" (an icon) and sections
    std::string params;        // empty: the whole feed
    bool section = false;      // a heading, not selectable
    bool fresh = false;        // the channel has new uploads
};

// What the watch page ("next") says about the video for this account: the
// current like and subscribe state, Watch later, the channel's avatar and
// where its comments start. `known` is false until an answer said so.
struct WatchState
{
    bool known = false;
    bool liked = false;
    bool disliked = false;
    bool subscribed = false;
    bool saved = false;
    std::string avatar_url;
    std::string comments_token; // the first comments page, for "next"
    std::string comments_count; // "477", as published
};

// One top-level comment, as published.
struct Comment
{
    std::string author; // "@handle"
    std::string avatar_url;
    std::string text;
    std::string age;     // "7 years ago"
    std::string likes;   // "49K"; empty for none
    std::string replies; // "728"; empty for none
    bool pinned = false;
};

struct CommentPage
{
    std::vector<Comment> items;
    std::string continuation; // empty = no further page
    std::string error;
};

struct FeedPage
{
    // The watch page only (InnerTube::related).
    WatchState watch;
    std::vector<FeedItem> items;
    // The feed's navigation, when the answer carries one (Subscriptions).
    std::vector<FeedNavEntry> nav;
    // Channels the same response carried (search only, in encounter order).
    std::vector<ChannelItem> channels;
    std::string continuation; // empty = no further page
    std::string error;
    bool ok() const
    {
        return error.empty();
    }
};

// Which decoder should turn the selected stream into frames. auto_detect uses
// the console decoder where the console decodes the codec (AVC, VP9) and falls
// back to software for the rest (AV1); software always decodes on the CPU;
// hardware forces the console decoder and refuses codecs it cannot take.
enum class DecodeMode
{
    auto_detect = 0,
    software = 1,
    hardware = 2,
};

// The three codec switches of the settings screen, plus the resolution cap and
// the decoder the player should use.
struct CodecChoice
{
    bool avc = true;
    bool vp9 = true;
    bool av1 = true;
    int max_height = 1080;
    DecodeMode decode = DecodeMode::auto_detect;
    bool prefer_highest_resolution = false;
};

// Load state of anything that arrives from the network.
enum class Load : unsigned char
{
    idle,
    loading,
    ready,
    failed,
};

} // namespace yt
