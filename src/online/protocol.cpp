// GoldenNote - Room protocol v1 reader, writer and URL/error rules (server/PROTOCOL.md).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/protocol.hpp"

#include "third_party/yyjson/yyjson.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hui::online
{

namespace
{

constexpr std::int64_t kMaxSafeInt = 9007199254740991LL; // 2^53 - 1
constexpr int kMinPosMs = -60000;
constexpr int kMaxPosMs = 1200000;
constexpr int kMaxScore = 10000;
constexpr int kMaxRound = 1000000;

bool read_int64(yyjson_val *val, std::int64_t *out)
{
    if (val == nullptr || !yyjson_is_int(val))
        return false;
    if (yyjson_is_uint(val))
    {
        const std::uint64_t u = yyjson_get_uint(val);
        if (u > static_cast<std::uint64_t>(kMaxSafeInt))
            return false;
        *out = static_cast<std::int64_t>(u);
        return true;
    }
    const std::int64_t v = yyjson_get_sint(val);
    if (v < -kMaxSafeInt || v > kMaxSafeInt)
        return false;
    *out = v;
    return true;
}

bool read_int_range(yyjson_val *val, int lo, int hi, int *out)
{
    std::int64_t v = 0;
    if (!read_int64(val, &v) || v < lo || v > hi)
        return false;
    *out = static_cast<int>(v);
    return true;
}

bool read_string(yyjson_val *val, std::string *out, std::size_t max_len = 256)
{
    if (val == nullptr || !yyjson_is_str(val))
        return false;
    const std::size_t len = yyjson_get_len(val);
    if (len > max_len)
        return false;
    out->assign(yyjson_get_str(val), len);
    return true;
}

bool read_name_tuple(yyjson_val *val, SingerName *out)
{
    if (val == nullptr || !yyjson_is_arr(val) || yyjson_arr_size(val) != 3)
        return false;
    SingerName n;
    if (!read_int_range(yyjson_arr_get(val, 0), 0, kMaxWordIndex, &n.first) ||
        !read_int_range(yyjson_arr_get(val, 1), 0, kMaxWordIndex, &n.second) ||
        !read_int_range(yyjson_arr_get(val, 2), 0, kMaxNameNumber, &n.number))
        return false;
    *out = n;
    return true;
}

ConsoleState parse_console_state(std::string_view s)
{
    if (s == "idle")
        return ConsoleState::idle;
    if (s == "asked")
        return ConsoleState::asked;
    if (s == "have")
        return ConsoleState::have;
    if (s == "missing")
        return ConsoleState::missing;
    if (s == "ready")
        return ConsoleState::ready;
    if (s == "singing")
        return ConsoleState::singing;
    if (s == "done")
        return ConsoleState::done;
    if (s == "gave_up")
        return ConsoleState::gave_up;
    if (s == "out")
        return ConsoleState::out;
    // PROTOCOL.md: an unknown state counts as idle.
    return ConsoleState::idle;
}

RoomPhase parse_phase(std::string_view s)
{
    if (s == "choosing")
        return RoomPhase::choosing;
    if (s == "preparing")
        return RoomPhase::preparing;
    if (s == "singing")
        return RoomPhase::singing;
    return RoomPhase::unknown;
}

LivePlaybackState parse_live_state(std::string_view s)
{
    if (s == "paused")
        return LivePlaybackState::paused;
    if (s == "stalled")
        return LivePlaybackState::stalled;
    return LivePlaybackState::playing;
}

const char *live_state_name(LivePlaybackState s)
{
    switch (s)
    {
    case LivePlaybackState::playing:
        return "playing";
    case LivePlaybackState::paused:
        return "paused";
    case LivePlaybackState::stalled:
        return "stalled";
    }
    return "playing";
}

LastReason parse_last_reason(std::string_view s)
{
    if (s == "sung")
        return LastReason::sung;
    if (s == "time")
        return LastReason::time;
    if (s == "stopped")
        return LastReason::stopped;
    if (s == "not_started")
        return LastReason::not_started;
    return LastReason::unknown;
}

bool is_ipv4_private_or_loopback(std::string_view host)
{
    int octets[4] = {};
    std::size_t pos = 0;
    for (int i = 0; i < 4; ++i)
    {
        if (pos >= host.size())
            return false;
        int val = 0;
        int digits = 0;
        while (pos < host.size() && host[pos] >= '0' && host[pos] <= '9')
        {
            val = val * 10 + (host[pos] - '0');
            if (++digits > 3 || val > 255)
                return false;
            ++pos;
        }
        if (digits == 0)
            return false;
        octets[i] = val;
        if (i < 3)
        {
            if (pos >= host.size() || host[pos] != '.')
                return false;
            ++pos;
        }
    }
    if (pos != host.size())
        return false;
    if (octets[0] == 127)
        return true;
    if (octets[0] == 10)
        return true;
    if (octets[0] == 192 && octets[1] == 168)
        return true;
    if (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31)
        return true;
    return false;
}

[[maybe_unused]] bool is_loopback_or_private_host(std::string_view host)
{
    if (host == "localhost" || host == "[::1]" || host == "::1")
        return true;
    return is_ipv4_private_or_loopback(host);
}

std::string finish_json(yyjson_mut_doc *doc)
{
    std::size_t len = 0;
    char *raw = yyjson_mut_write(doc, 0, &len);
    yyjson_mut_doc_free(doc);
    if (raw == nullptr)
        return {};
    std::string out;
    if (len <= kMaxClientMessageBytes)
        out.assign(raw, len);
    std::free(raw);
    return out;
}

} // namespace

std::string_view default_server_url()
{
    return GOLDENNOTE_ONLINE_SERVER;
}

std::optional<ParsedServerUrl> parse_server_url(std::string_view raw, bool allow_insecure_private)
{
    (void)allow_insecure_private;
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front())))
        raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back())))
        raw.remove_suffix(1);
    if (raw.empty() || raw.size() > 512)
        return std::nullopt;

    bool secure = false;
    std::string_view rest;
    if (raw.starts_with("wss://"))
    {
        secure = true;
        rest = raw.substr(6);
    }
    else if (raw.starts_with("https://"))
    {
        secure = true;
        rest = raw.substr(8);
    }
    else if (raw.starts_with("ws://"))
    {
        secure = false;
        rest = raw.substr(5);
    }
    else if (raw.starts_with("http://"))
    {
        secure = false;
        rest = raw.substr(7);
    }
    else
    {
        return std::nullopt;
    }

    if (rest.empty())
        return std::nullopt;

    // Reject control chars, spaces, userinfo, query or fragment.
    for (char c : rest)
    {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc <= 0x20 || uc >= 0x7f || c == '?' || c == '#' || c == '@')
            return std::nullopt;
    }

    const std::size_t slash = rest.find('/');
    const std::string_view authority =
        slash == std::string_view::npos ? rest : rest.substr(0, slash);
    std::string_view path =
        slash == std::string_view::npos ? std::string_view{} : rest.substr(slash);
    while (!path.empty() && path.back() == '/')
        path.remove_suffix(1);

    if (authority.empty())
        return std::nullopt;

    std::string_view host;
    if (authority.front() == '[')
    {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos)
            return std::nullopt;
        host = authority.substr(0, close + 1);
    }
    else
    {
        const std::size_t colon = authority.find(':');
        host = colon == std::string_view::npos ? authority : authority.substr(0, colon);
    }
    if (host.empty())
        return std::nullopt;

    if (!secure)
    {
#if (defined(__PROSPERO__) || defined(__PS4__)) && !defined(GOLDENNOTE_ALLOW_INSECURE_ONLINE)
        return std::nullopt;
#else
        if (!allow_insecure_private || !is_loopback_or_private_host(host))
            return std::nullopt;
#endif
    }

    ParsedServerUrl out;
    out.secure = secure;
    out.ws_base = secure ? "wss://" : "ws://";
    out.ws_base.append(authority);
    out.ws_base.append(path);
    return out;
}

bool is_valid_room_code(std::string_view code)
{
    if (code.size() != kRoomCodeLength)
        return false;
    for (char c : code)
    {
        if (kRoomCodeAlphabet.find(c) == std::string_view::npos)
            return false;
    }
    return true;
}

bool is_valid_hex32(std::string_view s, bool lowercase_only)
{
    if (s.size() != 32)
        return false;
    for (char c : s)
    {
        const bool digit = c >= '0' && c <= '9';
        const bool low = c >= 'a' && c <= 'f';
        const bool up = !lowercase_only && c >= 'A' && c <= 'F';
        if (!digit && !low && !up)
            return false;
    }
    return true;
}

bool is_valid_game_version(std::string_view v)
{
    int parts = 0;
    std::size_t i = 0;
    while (i < v.size() && parts < 3)
    {
        int digits = 0;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9')
        {
            ++digits;
            ++i;
        }
        if (digits < 1 || digits > 3)
            return false;
        ++parts;
        if (parts < 3)
        {
            if (i >= v.size() || v[i] != '.')
                return false;
            ++i;
        }
    }
    return parts == 3 && i == v.size();
}

std::string normalize_game_version(std::string_view raw)
{
    int nums[3] = {0, 0, 0};
    int part = 0;
    std::size_t i = 0;
    while (i < raw.size() && part < 3)
    {
        if (raw[i] >= '0' && raw[i] <= '9')
        {
            int val = 0;
            while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9')
            {
                val = std::min(999, val * 10 + (raw[i] - '0'));
                ++i;
            }
            nums[part++] = val;
        }
        else if (raw[i] == '.' && part > 0)
        {
            ++i;
        }
        else
        {
            break;
        }
    }
    if (part == 0)
        return "0.1.0";
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%d.%d.%d", nums[0], nums[1], nums[2]);
    return buf;
}

const RoomConsole *RoomSnapshot::find_console(int seat) const
{
    for (const RoomConsole &c : consoles)
    {
        if (c.seat == seat)
            return &c;
    }
    return nullptr;
}

bool sits_out(const RoomSnapshot &room, const RoomConsole &console, int place)
{
    bool has_chosen = false;
    if (room.round)
        for (const RoundSinger &singer : room.round->singers)
        {
            if (singer.seat != console.seat)
                continue;
            if (singer.place == place)
                return false;
            has_chosen = true;
        }
    return has_chosen;
}

std::optional<ServerMsg> parse_server_message(std::string_view json)
{
    if (json.empty() || json.size() > kMaxServerMessageBytes)
        return std::nullopt;

    yyjson_doc *doc = yyjson_read(json.data(), json.size(), 0);
    if (doc == nullptr)
        return std::nullopt;

    auto cleanup = [doc]() { yyjson_doc_free(doc); };

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (root == nullptr || !yyjson_is_obj(root))
    {
        cleanup();
        return std::nullopt;
    }

    std::string kind;
    if (!read_string(yyjson_obj_get(root, "t"), &kind, 32))
    {
        cleanup();
        return std::nullopt;
    }

    ServerMsg msg;
    if (kind == "pong")
    {
        msg.kind = ServerMsgKind::pong;
        cleanup();
        return msg;
    }

    if (kind == "clock")
    {
        if (!read_int64(yyjson_obj_get(root, "c"), &msg.clock.c) || msg.clock.c < 0 ||
            !read_int64(yyjson_obj_get(root, "s"), &msg.clock.s) || msg.clock.s < 0)
        {
            cleanup();
            return std::nullopt;
        }
        msg.kind = ServerMsgKind::clock;
        cleanup();
        return msg;
    }

    if (kind == "welcome")
    {
        if (!read_int_range(yyjson_obj_get(root, "protocol"), 1, 9999, &msg.welcome.protocol) ||
            !read_string(yyjson_obj_get(root, "code"), &msg.welcome.code, 16) ||
            !is_valid_room_code(msg.welcome.code) ||
            !read_int_range(yyjson_obj_get(root, "seat"), 1, kMaxConsoles, &msg.welcome.seat) ||
            !read_string(yyjson_obj_get(root, "secret"), &msg.welcome.secret, 64) ||
            !is_valid_hex32(msg.welcome.secret, false) ||
            !read_int_range(yyjson_obj_get(root, "n"), 0, 1000000, &msg.welcome.n))
        {
            cleanup();
            return std::nullopt;
        }
        msg.kind = ServerMsgKind::welcome;
        cleanup();
        return msg;
    }

    if (kind == "error")
    {
        yyjson_val *final_v = yyjson_obj_get(root, "final");
        if (!read_string(yyjson_obj_get(root, "code"), &msg.error.code, 64) || final_v == nullptr ||
            !yyjson_is_bool(final_v))
        {
            cleanup();
            return std::nullopt;
        }
        msg.error.is_final = yyjson_get_bool(final_v);
        if (yyjson_val *min_v = yyjson_obj_get(root, "min"))
        {
            int iv = 0;
            if (read_int_range(min_v, 0, 1000000, &iv))
                msg.error.min_int = iv;
            else
                (void)read_string(min_v, &msg.error.min_str, 32);
        }
        if (yyjson_val *max_v = yyjson_obj_get(root, "max"))
        {
            int iv = 0;
            if (read_int_range(max_v, 0, 1000000, &iv))
                msg.error.max_int = iv;
        }
        if (yyjson_val *wait_v = yyjson_obj_get(root, "wait"))
        {
            std::int64_t w = 0;
            if (read_int64(wait_v, &w) && w >= 0)
                msg.error.wait_ms = w;
        }
        if (yyjson_val *until_v = yyjson_obj_get(root, "until"))
        {
            std::int64_t u = 0;
            if (read_int64(until_v, &u) && u >= 0)
                msg.error.until_ms = u;
        }
        msg.kind = ServerMsgKind::error;
        cleanup();
        return msg;
    }

    if (kind == "live")
    {
        std::string state_s;
        yyjson_val *singers_v = yyjson_obj_get(root, "singers");
        if (!read_int_range(yyjson_obj_get(root, "seat"), 1, kMaxConsoles, &msg.live.seat) ||
            !read_int_range(yyjson_obj_get(root, "pos"), kMinPosMs, kMaxPosMs, &msg.live.pos) ||
            !read_string(yyjson_obj_get(root, "state"), &state_s, 32) || singers_v == nullptr ||
            !yyjson_is_arr(singers_v) || yyjson_arr_size(singers_v) > kMaxLocalSingers)
        {
            cleanup();
            return std::nullopt;
        }
        msg.live.state = parse_live_state(state_s);
        std::size_t idx = 0, max = 0;
        yyjson_val *sv = nullptr;
        yyjson_arr_foreach(singers_v, idx, max, sv)
        {
            if (!yyjson_is_obj(sv))
            {
                cleanup();
                return std::nullopt;
            }
            LiveSingerIn s;
            if (!read_int_range(yyjson_obj_get(sv, "place"), 1, kMaxLocalSingers, &s.place) ||
                !read_int_range(yyjson_obj_get(sv, "score"), 0, kMaxScore, &s.score))
            {
                cleanup();
                return std::nullopt;
            }
            if (yyjson_val *pv = yyjson_obj_get(sv, "phrases"); pv != nullptr && yyjson_is_arr(pv))
            {
                if (yyjson_arr_size(pv) > 4)
                {
                    cleanup();
                    return std::nullopt;
                }
                std::size_t pi = 0, pm = 0;
                yyjson_val *item = nullptr;
                yyjson_arr_foreach(pv, pi, pm, item)
                {
                    if (!yyjson_is_arr(item) || yyjson_arr_size(item) != 2)
                    {
                        cleanup();
                        return std::nullopt;
                    }
                    PhraseScore ps;
                    if (!read_int_range(yyjson_arr_get(item, 0), 0, 9999, &ps.phrase) ||
                        !read_int_range(yyjson_arr_get(item, 1), 0, 100, &ps.accuracy))
                    {
                        cleanup();
                        return std::nullopt;
                    }
                    s.phrases.push_back(ps);
                }
            }
            if (yyjson_val *tv = yyjson_obj_get(sv, "pitch"); tv != nullptr && yyjson_is_arr(tv))
            {
                if (yyjson_arr_size(tv) > 16)
                {
                    cleanup();
                    return std::nullopt;
                }
                std::size_t ti = 0, tm = 0;
                yyjson_val *item = nullptr;
                yyjson_arr_foreach(tv, ti, tm, item)
                {
                    if (yyjson_is_null(item))
                    {
                        s.pitch.push_back(std::nullopt);
                    }
                    else
                    {
                        int p = 0;
                        if (!read_int_range(item, -2000, 2000, &p))
                        {
                            cleanup();
                            return std::nullopt;
                        }
                        s.pitch.push_back(p);
                    }
                }
            }
            msg.live.singers.push_back(std::move(s));
        }
        msg.kind = ServerMsgKind::live;
        cleanup();
        return msg;
    }

    if (kind == "room")
    {
        std::string phase_s;
        yyjson_val *consoles_v = yyjson_obj_get(root, "consoles");
        if (!read_string(yyjson_obj_get(root, "phase"), &phase_s, 32) ||
            !read_int_range(yyjson_obj_get(root, "host"), 1, kMaxConsoles, &msg.room.host) ||
            consoles_v == nullptr || !yyjson_is_arr(consoles_v) ||
            yyjson_arr_size(consoles_v) > kMaxConsoles)
        {
            cleanup();
            return std::nullopt;
        }
        msg.room.phase = parse_phase(phase_s);

        std::size_t ci = 0, cm = 0;
        yyjson_val *cv = nullptr;
        yyjson_arr_foreach(consoles_v, ci, cm, cv)
        {
            if (!yyjson_is_obj(cv))
            {
                cleanup();
                return std::nullopt;
            }
            RoomConsole c;
            yyjson_val *on_v = yyjson_obj_get(cv, "online");
            std::string state_s;
            yyjson_val *sv = yyjson_obj_get(cv, "singers");
            if (!read_int_range(yyjson_obj_get(cv, "seat"), 1, kMaxConsoles, &c.seat) ||
                on_v == nullptr || !yyjson_is_bool(on_v) ||
                !read_string(yyjson_obj_get(cv, "game"), &c.game, 32) ||
                !read_string(yyjson_obj_get(cv, "state"), &state_s, 32) || sv == nullptr ||
                !yyjson_is_arr(sv) || yyjson_arr_size(sv) > kMaxLocalSingers)
            {
                cleanup();
                return std::nullopt;
            }
            c.online = yyjson_get_bool(on_v);
            c.state = parse_console_state(state_s);
            std::size_t si = 0, sm = 0;
            yyjson_val *sitem = nullptr;
            yyjson_arr_foreach(sv, si, sm, sitem)
            {
                if (!yyjson_is_obj(sitem))
                {
                    cleanup();
                    return std::nullopt;
                }
                SingerIdentity id;
                if (!read_int_range(yyjson_obj_get(sitem, "place"), 1, kMaxLocalSingers,
                                    &id.place) ||
                    !read_name_tuple(yyjson_obj_get(sitem, "name"), &id.name))
                {
                    cleanup();
                    return std::nullopt;
                }
                c.singers.push_back(id);
            }
            msg.room.consoles.push_back(std::move(c));
        }

        if (yyjson_val *rv = yyjson_obj_get(root, "round"); rv != nullptr && !yyjson_is_null(rv))
        {
            if (!yyjson_is_obj(rv))
            {
                cleanup();
                return std::nullopt;
            }
            RoundInfo r;
            yyjson_val *rs_v = yyjson_obj_get(rv, "singers");
            if (!read_int_range(yyjson_obj_get(rv, "round"), 1, kMaxRound, &r.round) ||
                !read_string(yyjson_obj_get(rv, "song"), &r.song, 64) ||
                !is_valid_hex32(r.song, true) || rs_v == nullptr || !yyjson_is_arr(rs_v) ||
                yyjson_arr_size(rs_v) > kMaxRoomSingers)
            {
                cleanup();
                return std::nullopt;
            }
            std::int64_t t = 0;
            if (read_int64(yyjson_obj_get(rv, "at"), &t) && t >= 0)
                r.at = t;
            if (read_int64(yyjson_obj_get(rv, "early"), &t) && t >= 0)
                r.early = t;
            if (read_int64(yyjson_obj_get(rv, "until"), &t) && t >= 0)
                r.until = t;

            std::size_t si = 0, sm = 0;
            yyjson_val *sitem = nullptr;
            yyjson_arr_foreach(rs_v, si, sm, sitem)
            {
                if (!yyjson_is_obj(sitem))
                {
                    cleanup();
                    return std::nullopt;
                }
                RoundSinger rs;
                if (!read_int_range(yyjson_obj_get(sitem, "seat"), 1, kMaxConsoles, &rs.seat) ||
                    !read_int_range(yyjson_obj_get(sitem, "place"), 1, kMaxLocalSingers,
                                    &rs.place) ||
                    !read_int_range(yyjson_obj_get(sitem, "part"), 1, 9, &rs.part) ||
                    !read_int_range(yyjson_obj_get(sitem, "difficulty"), 0, 2, &rs.difficulty))
                {
                    cleanup();
                    return std::nullopt;
                }
                r.singers.push_back(rs);
            }
            msg.room.round = std::move(r);
        }

        if (yyjson_val *lv = yyjson_obj_get(root, "last"); lv != nullptr && !yyjson_is_null(lv))
        {
            if (!yyjson_is_obj(lv))
            {
                cleanup();
                return std::nullopt;
            }
            LastRoundInfo last;
            std::string reason_s;
            yyjson_val *ls_v = yyjson_obj_get(lv, "singers");
            if (!read_int_range(yyjson_obj_get(lv, "round"), 1, kMaxRound, &last.round) ||
                !read_string(yyjson_obj_get(lv, "song"), &last.song, 64) ||
                !is_valid_hex32(last.song, true) ||
                !read_string(yyjson_obj_get(lv, "reason"), &reason_s, 32) || ls_v == nullptr ||
                !yyjson_is_arr(ls_v) || yyjson_arr_size(ls_v) > kMaxRoomSingers)
            {
                cleanup();
                return std::nullopt;
            }
            last.reason = parse_last_reason(reason_s);

            std::size_t si = 0, sm = 0;
            yyjson_val *sitem = nullptr;
            yyjson_arr_foreach(ls_v, si, sm, sitem)
            {
                if (!yyjson_is_obj(sitem))
                {
                    cleanup();
                    return std::nullopt;
                }
                LastSingerResult lsr;
                yyjson_val *done_v = yyjson_obj_get(sitem, "done");
                if (!read_int_range(yyjson_obj_get(sitem, "seat"), 1, kMaxConsoles, &lsr.seat) ||
                    !read_int_range(yyjson_obj_get(sitem, "place"), 1, kMaxLocalSingers,
                                    &lsr.place) ||
                    !read_int_range(yyjson_obj_get(sitem, "part"), 1, 9, &lsr.part) ||
                    !read_int_range(yyjson_obj_get(sitem, "difficulty"), 0, 2, &lsr.difficulty) ||
                    !read_name_tuple(yyjson_obj_get(sitem, "name"), &lsr.name) ||
                    !read_int_range(yyjson_obj_get(sitem, "score"), 0, kMaxScore, &lsr.score) ||
                    done_v == nullptr || !yyjson_is_bool(done_v))
                {
                    cleanup();
                    return std::nullopt;
                }
                lsr.done = yyjson_get_bool(done_v);
                last.singers.push_back(lsr);
            }
            msg.room.last = std::move(last);
        }

        msg.kind = ServerMsgKind::room;
        cleanup();
        return msg;
    }

    // Forward compatibility: unknown message kinds are ignored.
    msg.kind = ServerMsgKind::ignored;
    cleanup();
    return msg;
}

std::string encode_hello(std::string_view game_version, int scoring_version,
                         const std::vector<SingerIdentity> &singers,
                         const std::optional<BackSeat> &back)
{
    if (singers.empty() || singers.size() > kMaxLocalSingers || scoring_version < 1 ||
        scoring_version > 9999)
        return {};

    const std::string ver = is_valid_game_version(game_version)
                                ? std::string(game_version)
                                : normalize_game_version(game_version);
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "hello");
    yyjson_mut_obj_add_int(doc, root, "protocol", kProtocolVersion);
    yyjson_mut_obj_add_strncpy(doc, root, "game", ver.data(), ver.size());
    yyjson_mut_obj_add_int(doc, root, "scoring", scoring_version);

    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    for (const SingerIdentity &s : singers)
    {
        yyjson_mut_val *so = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_int(doc, so, "place", std::clamp(s.place, 1, kMaxLocalSingers));
        yyjson_mut_val *na = yyjson_mut_arr(doc);
        yyjson_mut_arr_add_int(doc, na, std::clamp(s.name.first, 0, kMaxWordIndex));
        yyjson_mut_arr_add_int(doc, na, std::clamp(s.name.second, 0, kMaxWordIndex));
        yyjson_mut_arr_add_int(doc, na, std::clamp(s.name.number, 0, kMaxNameNumber));
        yyjson_mut_obj_add_val(doc, so, "name", na);
        yyjson_mut_arr_append(arr, so);
    }
    yyjson_mut_obj_add_val(doc, root, "singers", arr);

    if (back.has_value() && back->seat >= 1 && back->seat <= kMaxConsoles &&
        is_valid_hex32(back->secret, false))
    {
        yyjson_mut_val *bo = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_int(doc, bo, "seat", back->seat);
        yyjson_mut_obj_add_strncpy(doc, bo, "secret", back->secret.data(), back->secret.size());
        yyjson_mut_obj_add_val(doc, root, "back", bo);
    }
    return finish_json(doc);
}

std::string encode_clock(std::int64_t c)
{
    if (c < 0 || c > kMaxSafeInt)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "clock");
    yyjson_mut_obj_add_sint(doc, root, "c", c);
    return finish_json(doc);
}

std::string encode_ping()
{
    // PROTOCOL.md: MUST be exactly these 12 characters so the provider answers without waking the
    // room.
    return "{\"t\":\"ping\"}";
}

std::string encode_song(std::string_view fingerprint)
{
    if (!is_valid_hex32(fingerprint, true))
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "song");
    yyjson_mut_obj_add_strncpy(doc, root, "song", fingerprint.data(), fingerprint.size());
    return finish_json(doc);
}

std::string encode_have(int round, bool have)
{
    if (round < 1)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "have");
    yyjson_mut_obj_add_int(doc, root, "round", round);
    yyjson_mut_obj_add_bool(doc, root, "have", have);
    return finish_json(doc);
}

std::string encode_ready(int round, const std::vector<SingerChoice> &singers)
{
    if (round < 1 || singers.empty() || singers.size() > kMaxLocalSingers)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "ready");
    yyjson_mut_obj_add_int(doc, root, "round", round);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    for (const SingerChoice &s : singers)
    {
        yyjson_mut_val *so = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_int(doc, so, "place", std::clamp(s.place, 1, kMaxLocalSingers));
        yyjson_mut_obj_add_int(doc, so, "part", std::clamp(s.part, 1, 9));
        yyjson_mut_obj_add_int(doc, so, "difficulty", std::clamp(s.difficulty, 0, 2));
        yyjson_mut_arr_append(arr, so);
    }
    yyjson_mut_obj_add_val(doc, root, "singers", arr);
    return finish_json(doc);
}

std::string encode_start(int round)
{
    if (round < 1)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "start");
    yyjson_mut_obj_add_int(doc, root, "round", round);
    return finish_json(doc);
}

std::string encode_cancel(int round)
{
    if (round < 1)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "cancel");
    yyjson_mut_obj_add_int(doc, root, "round", round);
    return finish_json(doc);
}

std::string encode_live(int round, int n, int pos_ms, LivePlaybackState state,
                        const std::vector<LiveSingerOut> &singers)
{
    if (round < 1 || n < 1 || n > 1000000 || singers.empty() || singers.size() > kMaxLocalSingers)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "live");
    yyjson_mut_obj_add_int(doc, root, "round", round);
    yyjson_mut_obj_add_int(doc, root, "n", n);
    yyjson_mut_obj_add_int(doc, root, "pos", std::clamp(pos_ms, kMinPosMs, kMaxPosMs));
    yyjson_mut_obj_add_str(doc, root, "state", live_state_name(state));

    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    for (const LiveSingerOut &s : singers)
    {
        yyjson_mut_val *so = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_int(doc, so, "place", std::clamp(s.place, 1, kMaxLocalSingers));
        yyjson_mut_obj_add_int(doc, so, "score", std::clamp(s.score, 0, kMaxScore));
        if (!s.phrases.empty())
        {
            yyjson_mut_val *pa = yyjson_mut_arr(doc);
            const std::size_t count = std::min<std::size_t>(s.phrases.size(), 4);
            for (std::size_t i = 0; i < count; ++i)
            {
                yyjson_mut_val *pair = yyjson_mut_arr(doc);
                yyjson_mut_arr_add_int(doc, pair, std::clamp(s.phrases[i].phrase, 0, 9999));
                yyjson_mut_arr_add_int(doc, pair, std::clamp(s.phrases[i].accuracy, 0, 100));
                yyjson_mut_arr_append(pa, pair);
            }
            yyjson_mut_obj_add_val(doc, so, "phrases", pa);
        }
        if (!s.pitch.empty())
        {
            yyjson_mut_val *ta = yyjson_mut_arr(doc);
            const std::size_t count = std::min<std::size_t>(s.pitch.size(), 16);
            for (std::size_t i = 0; i < count; ++i)
            {
                if (s.pitch[i].has_value())
                    yyjson_mut_arr_add_int(doc, ta, std::clamp(*s.pitch[i], -2000, 2000));
                else
                    yyjson_mut_arr_add_null(doc, ta);
            }
            yyjson_mut_obj_add_val(doc, so, "pitch", ta);
        }
        yyjson_mut_arr_append(arr, so);
    }
    yyjson_mut_obj_add_val(doc, root, "singers", arr);
    return finish_json(doc);
}

std::string encode_done(int round, const std::vector<std::pair<int, int>> &place_scores)
{
    if (round < 1 || place_scores.empty() || place_scores.size() > kMaxLocalSingers)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "done");
    yyjson_mut_obj_add_int(doc, root, "round", round);
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    for (const auto &[place, score] : place_scores)
    {
        yyjson_mut_val *so = yyjson_mut_obj(doc);
        yyjson_mut_obj_add_int(doc, so, "place", std::clamp(place, 1, kMaxLocalSingers));
        yyjson_mut_obj_add_int(doc, so, "score", std::clamp(score, 0, kMaxScore));
        yyjson_mut_arr_append(arr, so);
    }
    yyjson_mut_obj_add_val(doc, root, "singers", arr);
    return finish_json(doc);
}

std::string encode_give_up(int round)
{
    if (round < 1)
        return {};
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(doc);
    yyjson_mut_doc_set_root(doc, root);
    yyjson_mut_obj_add_str(doc, root, "t", "give_up");
    yyjson_mut_obj_add_int(doc, root, "round", round);
    return finish_json(doc);
}

std::string encode_leave()
{
    return "{\"t\":\"leave\"}";
}

ErrorGuidance describe_http_failure(long status, std::string_view room_error_header,
                                    int retry_after_s, std::string_view transport_error,
                                    bool has_seat)
{
    ErrorGuidance g;
    g.should_reconnect = has_seat;
    if (status == 0)
    {
        if (transport_error == "tls")
            g.message = "Could not verify the server's certificate.";
        else if (transport_error == "timeout")
            g.message = "The server did not answer in time.";
        else
            g.message = "Could not reach the server. Check your internet.";
        return g;
    }

    if (room_error_header == "no_room")
    {
        g.message = has_seat ? "The room has closed."
                             : "No room has that code. Check the letters and try again.";
        g.should_reconnect = false;
        g.clear_saved_room = true;
        return g;
    }
    if (room_error_header == "wait" || (status == 429 && !room_error_header.empty()))
    {
        // Counted per address, so the other consoles of this home may have used it up.
        g.retry_after_s = retry_after_s > 0 ? retry_after_s : 60;
        g.message = has_seat ? "Too many attempts from your network."
                             : "Too many attempts. Please wait a minute and try again.";
        return g;
    }
    if (room_error_header == "busy")
    {
        g.retry_after_s = std::max(10, retry_after_s);
        g.message = has_seat ? "This room is busy right now."
                             : "This room is busy right now. Try again in a few seconds.";
        return g;
    }
    if (room_error_header == "limit")
    {
        g.retry_after_s = retry_after_s > 0 ? retry_after_s : 60;
        g.used_up = true;
        g.message = "Online play is full for today.";
        return g;
    }
    if (room_error_header == "broken")
    {
        g.retry_after_s = retry_after_s;
        g.message = has_seat ? "The online server hit a problem."
                             : "The online server hit a problem. Try again in a moment.";
        return g;
    }
    // From here on nothing gets better quickly, so ask at most once a minute.
    g.retry_after_s = std::max(60, retry_after_s);
    if (room_error_header == "not_allowed" || room_error_header == "not_found" ||
        room_error_header == "websocket")
    {
        g.message = has_seat ? "The server refuses this connection."
                             : "This version of the game could not talk to the server. "
                               "Please update.";
        return g;
    }
    // Anything else, or no X-Room-Error, also with 404: the provider answered instead of the
    // server and knows nothing about rooms.
    g.message = has_seat ? "Online play isn't available right now."
                         : "Online play isn't available right now. Please try again later.";
    return g;
}

ErrorGuidance describe_close_code(int close_code, const std::optional<ErrorMsg> &last_error,
                                  int local_scoring_version, bool has_seat)
{
    ErrorGuidance g;
    g.should_reconnect = has_seat;
    const auto is_final = [&g]()
    {
        g.should_reconnect = false;
        g.clear_saved_room = true;
    };
    switch (close_code)
    {
    case 4000:
    case 4001:
    case 4002:
    case 4003:
        // Our own fault, but the seat is kept: most likely the next connection goes well.
        g.message = has_seat ? "Something went wrong talking to the server."
                             : "Something went wrong talking to the server. Please try again.";
        return g;
    case 4004:
        is_final();
        if (last_error && last_error->min_int && kProtocolVersion < *last_error->min_int)
            g.message = "Please update the game to play online.";
        else
            g.message = "The server isn't ready for this version of the game yet.";
        return g;
    case 4005:
        is_final();
        if (last_error && !last_error->min_str.empty())
            g.message = "Please update the game (version " + last_error->min_str + " or newer).";
        else
            g.message = "Please update the game to play online.";
        return g;
    case 4006:
        is_final();
        if (last_error && last_error->min_int)
        {
            if (local_scoring_version < *last_error->min_int)
                g.message = "The others play a newer version of the game. Please update.";
            else
                g.message = "The others play an older version of the game.";
        }
        else
        {
            g.message = "The others play another version of the game.";
        }
        return g;
    case 4007:
        if (has_seat)
        {
            // Our seat is still ours; only the singers we brought along are too many.
            g.message = "No room for another singer.";
            g.without_new_singers = true;
            return g;
        }
        is_final();
        g.message = "This room is full (4 consoles or 8 singers at most).";
        return g;
    case 4008:
        is_final();
        g.message = "Your seat in the room expired.";
        g.retry_without_back = true;
        return g;
    case 4009:
        // PROTOCOL.md: MUST NOT reconnect automatically after `replaced`.
        is_final();
        g.message = "This seat was taken over by another connection.";
        return g;
    case 4010:
        g.message = "The server didn't hear from this console.";
        return g;
    case 4011:
        is_final();
        g.message = "The room closed after 30 minutes without activity.";
        return g;
    case 4012:
        g.message = "Online play is full for today.";
        g.used_up = true;
        g.retry_after_s = 60; // the caller knows the server's time and can do better
        return g;
    case 4013:
        g.message = has_seat ? "The server hit a problem."
                             : "The online server hit a problem. Try again in a moment.";
        return g;
    case 4014:
        is_final();
        g.message = "Left the room.";
        return g;
    default:
        g.message = has_seat ? "Connection lost." : "The connection broke. Please try again.";
        return g;
    }
}

std::string describe_non_final_error(const ErrorMsg &err)
{
    if (err.code == "not_host")
        return "Only the host can do that.";
    if (err.code == "phase")
        return "A song is already running. Stop it first.";
    if (err.code == "not_ready")
        return "Confirm your own setup before starting.";
    if (err.code == "early")
    {
        if (err.wait_ms && *err.wait_ms > 0)
        {
            const int secs = static_cast<int>((*err.wait_ms + 999) / 1000);
            return "Others are still loading. You can start in " + std::to_string(secs) + " s.";
        }
        return "Others are still loading. Wait a moment.";
    }
    if (err.code == "full")
        return "No room for another singer. A room holds eight.";
    if (err.code == "singers" || err.code == "format")
        return "The server could not apply that change. Try again.";
    return "Action could not be carried out right now.";
}

} // namespace hui::online
