// GoldenNote - Room protocol v1 types, reader, writer and URL/error rules (server/PROTOCOL.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "online/names.hpp"
#include "online/server_address.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hui::online
{

inline constexpr int kProtocolVersion = 1;
inline constexpr std::size_t kRoomCodeLength = 5;
inline constexpr std::string_view kRoomCodeAlphabet = "BCDFGHJKMNPQRSTVWXZ";
inline constexpr std::size_t kMaxClientMessageBytes = 2048;
inline constexpr std::size_t kMaxServerMessageBytes = 4096;
inline constexpr int kMaxConsoles = 4;
inline constexpr int kMaxLocalSingers = 4;
inline constexpr int kMaxRoomSingers = 8;

// Build-time server address; defaults to GOLDENNOTE_ONLINE_SERVER_DEFAULT
// (src/online/server_address.hpp). Empty means online play is not available yet.
#ifndef GOLDENNOTE_ONLINE_SERVER
#define GOLDENNOTE_ONLINE_SERVER GOLDENNOTE_ONLINE_SERVER_DEFAULT
#endif

// Default server address compiled into this binary (empty unless set at build time).
std::string_view default_server_url();

struct ParsedServerUrl
{
    std::string ws_base; // "wss://host[:port][path]" or "ws://host[:port][path]" (no trailing '/')
    bool secure = true;
};

// Validates and normalizes a server address. Plain ws:// / http:// is accepted ONLY for
// loopback and RFC1918 private addresses when `allow_insecure_private` is true (and never
// in a console release build).
std::optional<ParsedServerUrl> parse_server_url(std::string_view raw,
                                                bool allow_insecure_private = true);

bool is_valid_room_code(std::string_view code);
bool is_valid_hex32(std::string_view s, bool lowercase_only = false);
bool is_valid_game_version(std::string_view v);

// Normalizes a game version string (e.g. "01.00.000" or "0.1.0") to valid protocol format.
std::string normalize_game_version(std::string_view raw);

enum class RoomPhase
{
    choosing,
    preparing,
    singing,
    unknown,
};

enum class ConsoleState
{
    idle,
    asked,
    have,
    missing,
    ready,
    singing,
    done,
    gave_up,
    out,
};

enum class LivePlaybackState
{
    playing,
    paused,
    stalled,
};

enum class LastReason
{
    sung,
    time,
    stopped,
    not_started,
    unknown,
};

struct SingerIdentity
{
    int place = 1; // 1..4
    SingerName name{};

    bool operator==(const SingerIdentity &) const = default;
};

struct SingerChoice
{
    int place = 1;      // 1..4
    int part = 1;       // 1..9
    int difficulty = 1; // 0 easy, 1 normal, 2 hard

    bool operator==(const SingerChoice &) const = default;
};

struct RoomConsole
{
    int seat = 1; // 1..4
    bool online = false;
    std::string game;
    ConsoleState state = ConsoleState::idle;
    std::vector<SingerIdentity> singers;
};

struct RoundSinger
{
    int seat = 1;       // 1..4
    int place = 1;      // 1..4
    int part = 1;       // 1..9
    int difficulty = 1; // 0..2
};

struct RoundInfo
{
    int round = 0;
    std::string song; // 32 lowercase hex fingerprint
    std::optional<std::int64_t> at;
    std::optional<std::int64_t> early;
    std::optional<std::int64_t> until;
    std::vector<RoundSinger> singers;
};

struct LastSingerResult
{
    int seat = 1;
    int place = 1;
    int part = 1;
    int difficulty = 1;
    SingerName name{};
    int score = 0;
    bool done = false;
};

struct LastRoundInfo
{
    int round = 0;
    std::string song;
    LastReason reason = LastReason::unknown;
    std::vector<LastSingerResult> singers;
};

struct RoomSnapshot
{
    RoomPhase phase = RoomPhase::choosing;
    int host = 1;
    std::vector<RoomConsole> consoles;
    std::optional<RoundInfo> round;
    std::optional<LastRoundInfo> last;

    const RoomConsole *find_console(int seat) const;
};

// Whether this singer of a console that has chosen, or sings, isn't in the song. False as long as
// the console hasn't said who sings.
bool sits_out(const RoomSnapshot &room, const RoomConsole &console, int place);

struct PhraseScore
{
    int phrase = 0;   // 0..9999
    int accuracy = 0; // 0..100
};

struct LiveSingerOut
{
    int place = 1;
    int score = 0;
    std::vector<PhraseScore> phrases;      // at most 4
    std::vector<std::optional<int>> pitch; // at most 16, tenths of a semitone (-2000..2000)
};

struct LiveSingerIn
{
    int place = 1;
    int score = 0;
    std::vector<PhraseScore> phrases;
    std::vector<std::optional<int>> pitch;
};

struct WelcomeMsg
{
    int protocol = 1;
    std::string code;
    int seat = 1;
    std::string secret; // 32 hex digits; never log
    int n = 0;
};

struct LiveInMsg
{
    int seat = 1;
    int pos = 0;
    LivePlaybackState state = LivePlaybackState::playing;
    std::vector<LiveSingerIn> singers;
};

struct ClockMsg
{
    std::int64_t c = 0;
    std::int64_t s = 0;
};

struct ErrorMsg
{
    std::string code;
    bool is_final = false;
    std::optional<int> min_int;
    std::optional<int> max_int;
    std::string min_str;
    std::optional<std::int64_t> wait_ms;
    std::optional<std::int64_t> until_ms;
};

enum class ServerMsgKind
{
    ignored, // unknown `t` or valid-but-ignored message
    welcome,
    room,
    live,
    clock,
    pong,
    error,
};

struct ServerMsg
{
    ServerMsgKind kind = ServerMsgKind::ignored;
    WelcomeMsg welcome;
    RoomSnapshot room;
    LiveInMsg live;
    ClockMsg clock;
    ErrorMsg error;
};

// Parses one server WebSocket text frame. Never throws or crashes on arbitrary bytes.
// Returns std::nullopt on malformed JSON or invalid required fields.
// Returns ServerMsgKind::ignored on unknown `t` (per PROTOCOL.md forward compatibility).
std::optional<ServerMsg> parse_server_message(std::string_view json);

// ---- Client message encoders (empty string on invalid arguments / > 2048 bytes) ----

struct BackSeat
{
    int seat = 0;
    std::string secret;
};

std::string encode_hello(std::string_view game_version, int scoring_version,
                         const std::vector<SingerIdentity> &singers,
                         const std::optional<BackSeat> &back = std::nullopt);
std::string encode_clock(std::int64_t c);
std::string encode_ping(); // Always exactly 12 bytes: {"t":"ping"}
std::string encode_song(std::string_view fingerprint);
std::string encode_have(int round, bool have);
std::string encode_ready(int round, const std::vector<SingerChoice> &singers);
std::string encode_start(int round);
std::string encode_cancel(int round);
std::string encode_live(int round, int n, int pos_ms, LivePlaybackState state,
                        const std::vector<LiveSingerOut> &singers);
std::string encode_done(int round, const std::vector<std::pair<int, int>> &place_scores);
std::string encode_give_up(int round);
std::string encode_leave();

// ---- Player-facing error / close descriptions ----

struct ErrorGuidance
{
    std::string message;
    bool should_reconnect = false;    // only ever true for a console that has a seat
    bool retry_without_back = false;  // the seat is gone, the room may still be there
    bool without_new_singers = false; // return with the singers the room knows already
    bool clear_saved_room = false;
    bool used_up = false;  // the server's free day: no song keeps the seat any longer
    int retry_after_s = 0; // not before; 0: the client's own pauses
};

// `has_seat`: this console was in the room and wants back. Then it goes on trying unless the
// answer is final for the seat; somebody who only wants in is told what happened instead.
ErrorGuidance describe_http_failure(long status, std::string_view room_error_header,
                                    int retry_after_s, std::string_view transport_error,
                                    bool has_seat = false);
ErrorGuidance describe_close_code(int close_code, const std::optional<ErrorMsg> &last_error,
                                  int local_scoring_version, bool has_seat = false);
std::string describe_non_final_error(const ErrorMsg &err);

} // namespace hui::online
