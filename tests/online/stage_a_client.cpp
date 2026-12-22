// GoldenNote - Stage A real-server integration test for OnlineClient + libcurl WebSockets.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "client_trace.hpp"
#include "online/client.hpp"
#include "online/clock.hpp"
#include "online/protocol.hpp"
#include "online/ws_connect_only.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using namespace hui::online;

constexpr const char *kSongA = "0123456789abcdef0123456789abcdef";
constexpr const char *kSongB = "fedcba9876543210fedcba9876543210";

constexpr std::int64_t kPatienceMs = 60000;

// A client that notes everything that changes, so that a failed check can tell all of it.
class Player : public OnlineClient
{
  public:
    explicit Player(std::string name) : name_(std::move(name))
    {
        if (const char *tr = std::getenv("ONLINE_WS_TRANSPORT");
            tr != nullptr && std::strcmp(tr, "connect-only") == 0)
        {
            set_ws_factory([]() { return make_connect_only_ws_connection(); });
        }
        all().push_back(this);
        set_game_version("1.0.0");
    }
    ~Player()
    {
        std::erase(all(), this);
    }
    void poll()
    {
        OnlineClient::poll();
        std::string now = hui::online::test::describe(*this);
        if (const std::string notice = take_notice(); !notice.empty())
            now += " notice \"" + notice + "\"";
        if (history_.empty() || history_.back().second != now)
            history_.emplace_back(steady_now_ms(), std::move(now));
        if (!last_answer().empty() && (answers_.empty() || answers_.back() != last_answer()))
            answers_.push_back(last_answer());
    }
    // Every different answer that kept it out, in order.
    const std::vector<std::string> &answers() const
    {
        return answers_;
    }
    static std::vector<Player *> &all()
    {
        static std::vector<Player *> players;
        return players;
    }
    static void tell(std::int64_t since_ms)
    {
        for (Player *p : all())
        {
            p->poll();
            std::cerr << "  " << p->name_ << ":\n";
            for (const auto &[at, what] : p->history_)
                std::cerr << "    " << static_cast<double>((at - since_ms) / 100) / 10 << " s "
                          << what << "\n";
        }
    }

  private:
    std::string name_;
    std::vector<std::pair<std::int64_t, std::string>> history_;
    std::vector<std::string> answers_;
};

const std::int64_t kBegin = steady_now_ms();

// All clients are served, as in a game whose frames go on.
template <typename Pred> bool wait_until(Pred pred, std::int64_t timeout_ms = kPatienceMs)
{
    const std::int64_t end = steady_now_ms() + timeout_ms;
    do
    {
        for (Player *p : Player::all())
            p->poll();
        if (pred())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    } while (steady_now_ms() < end);
    return false;
}

#define CHECK(cond, msg)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            std::cerr << "FAIL: " << (msg) << " (" << __FILE__ << ":" << __LINE__ << ")\n";        \
            Player::tell(kBegin);                                                                  \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

void say(const char *what)
{
    std::cout << what << "\n" << std::flush;
}

int run_core_scenarios(const std::string &url)
{
    // 1. Create room and join room.
    Player host("host");
    CHECK(host.create_room(url, {{1, {1, 2, 10}}}), "host create_room");
    CHECK(wait_until([&]() { return host.has_room() && host.has_clock_offset(); }),
          "host welcome + room + clock");
    const std::string code = host.room_code();
    CHECK(is_valid_room_code(code), "valid room code");
    CHECK(host.is_host(), "seat 1 is host");

    // 2. Wrong code -> 404 no_room.
    {
        Player bad("wrong code");
        std::string wrong = code;
        wrong[0] = (wrong[0] == 'B') ? 'C' : 'B';
        CHECK(bad.join_room(url, wrong, {{1, {5, 6, 7}}}), "join wrong code");
        CHECK(wait_until([&]() { return bad.state() == ConnectionState::failed; }),
              "wrong code fails");
        CHECK(!bad.status_message().empty(), "wrong code message");
    }

    // 3. Second console joins.
    Player guest("guest");
    CHECK(guest.join_room(url, code, {{1, {3, 4, 20}}}), "guest join");
    CHECK(wait_until(
              [&]() {
                  return guest.has_room() && guest.has_clock_offset() &&
                         host.room().consoles.size() == 2;
              }),
          "guest joined");

    // 4. Full room (add 2 more consoles -> 4 total, then 5th fails with 4007).
    {
        Player c3("third"), c4("fourth"), c5("fifth");
        CHECK(c3.join_room(url, code, {{1, {7, 8, 30}}}), "c3 join");
        CHECK(c4.join_room(url, code, {{1, {9, 10, 40}}}), "c4 join");
        CHECK(wait_until([&]() { return c4.has_room() && c4.room().consoles.size() == 4; }),
              "4 consoles in room");
        CHECK(c5.join_room(url, code, {{1, {11, 12, 50}}}), "c5 join");
        CHECK(wait_until([&]() { return c5.state() == ConnectionState::failed; }),
              "5th console rejected");
        CHECK(c5.last_close_code() == 4007, "full room close code 4007");
        c3.leave();
        c4.leave();
        CHECK(wait_until([&]() { return host.room().consoles.size() == 2; }), "c3/c4 left cleanly");
    }

    // 5. Song missing + start without the missing console.
    host.send_song(kSongA);
    CHECK(wait_until(
              [&]()
              {
                  return host.room().phase == RoomPhase::preparing &&
                         guest.room().phase == RoomPhase::preparing;
              }),
          "both preparing song A");
    const int r1 = host.room().round->round;
    guest.send_have(r1, false);
    host.send_ready(r1, {{1, 1, 1}});
    CHECK(wait_until(
              [&]()
              {
                  const auto *gc = host.room().find_console(guest.my_seat());
                  const auto *hc = host.room().find_console(host.my_seat());
                  return gc && gc->state == ConsoleState::missing && hc &&
                         hc->state == ConsoleState::ready;
              }),
          "guest missing, host ready");
    // Host starts without guest.
    host.send_start(r1);
    CHECK(wait_until(
              [&]() {
                  return host.room().phase == RoomPhase::singing &&
                         guest.room().phase == RoomPhase::singing;
              }),
          "started without missing guest");
    const auto *guest_in_r1 = host.room().find_console(guest.my_seat());
    CHECK(guest_in_r1 && guest_in_r1->state == ConsoleState::out, "missing guest is out");
    host.send_done(r1, {{1, 7500}});
    CHECK(wait_until([&]() { return host.room().phase == RoomPhase::choosing; }),
          "round 1 finished");
    CHECK(host.room().last.has_value() && host.room().last->singers.size() == 1 &&
              host.room().last->singers[0].score == 7500,
          "round 1 results match");

    // 6. Change of choice while preparing + normal singing + live + done.
    host.send_song(kSongB);
    CHECK(wait_until(
              [&]()
              {
                  return host.room().phase == RoomPhase::preparing &&
                         guest.room().phase == RoomPhase::preparing &&
                         host.room().round->round > r1;
              }),
          "both preparing song B");
    const int r2 = host.room().round->round;
    guest.send_have(r2, true);
    // Host chooses Easy, then changes to Hard before guest is ready.
    host.send_ready(r2, {{1, 1, 0}});
    CHECK(wait_until(
              [&]()
              {
                  return guest.room().round && guest.room().round->singers.size() == 1 &&
                         guest.room().round->singers[0].difficulty == 0;
              }),
          "guest sees host initial choice");
    host.send_ready(r2, {{1, 1, 2}});
    CHECK(wait_until(
              [&]()
              {
                  return guest.room().round && guest.room().round->singers.size() == 1 &&
                         guest.room().round->singers[0].difficulty == 2;
              }),
          "guest sees host changed choice to Hard");
    // Guest sends ready -> server starts automatically.
    guest.send_ready(r2, {{1, 1, 1}});
    CHECK(wait_until(
              [&]() {
                  return host.room().phase == RoomPhase::singing &&
                         guest.room().phase == RoomPhase::singing;
              }),
          "auto-start when all ready");

    // Wait until ~0.5s before `at` so server accepts `live` (PROTOCOL.md: from 1 s before `at`).
    const std::int64_t wait_target = host.local_start_time_ms() - 500;
    while (steady_now_ms() < wait_target)
    {
        host.poll();
        guest.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    host.send_live(r2, 500, LivePlaybackState::playing, {{1, 3200, {{0, 95}}, {10, 12}}});
    guest.send_live(r2, 500, LivePlaybackState::playing, {{1, 4100, {{0, 98}}, {14, 15}}});
    CHECK(wait_until([&]()
                     { return !host.remote_singers().empty() && !guest.remote_singers().empty(); }),
          "both received live scores");
    CHECK(host.remote_singers()[0].score == 4100, "host got guest live score");
    CHECK(guest.remote_singers()[0].score == 3200, "guest got host live score");

    host.send_done(r2, {{1, 8200}});
    guest.send_done(r2, {{1, 9100}});
    CHECK(wait_until(
              [&]() {
                  return host.room().phase == RoomPhase::choosing &&
                         guest.room().phase == RoomPhase::choosing;
              }),
          "round 2 finished");
    CHECK(guest.room().last.has_value() && guest.room().last->singers.size() == 2,
          "round 2 has both singers");

    // 7. Replaced (same seat+secret connects elsewhere -> old gets 4009 and does NOT reconnect).
    const auto saved = guest.saved_room();
    CHECK(saved.has_value(), "guest has saved room");
    Player clone("clone");
    CHECK(
        clone.join_room(url, saved->code, {{1, {3, 4, 20}}}, BackSeat{saved->seat, saved->secret}),
        "clone returning with same seat+secret");
    CHECK(wait_until(
              [&]() {
                  return clone.has_room() && guest.state() == ConnectionState::failed &&
                         guest.was_replaced();
              }),
          "guest replaced (4009)");
    CHECK(guest.last_close_code() == 4009, "replaced close code 4009");

    // 8. Host leaves -> host passes on to clone!
    host.leave();
    CHECK(wait_until([&]() { return clone.is_host(); }), "host passed on to clone");
    clone.leave();
    say("PASS: core scenarios");
    return 0;
}

// Host and guest sing: both in the round, `live` and `done` still to come.
int begin_song(Player &host, Player &guest, const std::string &host_url,
               const std::string &guest_url, int *round)
{
    CHECK(host.create_room(host_url, {{1, {1, 2, 1}}}), "host create");
    CHECK(wait_until([&] { return host.has_room(); }), "host in room");
    CHECK(guest.join_room(guest_url, host.room_code(), {{1, {3, 4, 2}}}), "guest join");
    CHECK(wait_until([&] { return guest.has_room() && host.room().consoles.size() == 2; }),
          "guest in room");
    host.send_song(kSongA);
    CHECK(wait_until(
              [&]
              {
                  return host.room().phase == RoomPhase::preparing &&
                         guest.room().phase == RoomPhase::preparing;
              }),
          "preparing");
    *round = host.room().round->round;
    guest.send_have(*round, true);
    host.send_ready(*round, {{1, 1, 1}});
    guest.send_ready(*round, {{1, 1, 1}});
    CHECK(wait_until(
              [&] {
                  return host.room().phase == RoomPhase::singing &&
                         guest.room().phase == RoomPhase::singing;
              }),
          "singing");
    CHECK(wait_until([&] { return steady_now_ms() >= host.local_start_time_ms(); }), "song begins");
    return 0;
}

// Sings on until `back` says that everything is as before. The last score is returned.
template <typename Back> bool sing_until(std::vector<Player *> singers, int round, Back back)
{
    const std::int64_t begin = singers[0]->local_start_time_ms();
    std::int64_t next = 0;
    return wait_until(
        [&]
        {
            const std::int64_t pos = steady_now_ms() - begin;
            if (pos >= next)
            {
                next = pos + 500;
                for (Player *p : singers)
                    p->send_live(
                        round, static_cast<int>(pos), LivePlaybackState::playing,
                        {{1, static_cast<int>(std::min<std::int64_t>(pos / 50, 9000)), {}, {}}});
            }
            return back();
        },
        3 * kPatienceMs);
}

bool in_song(const Player &p, int round)
{
    return p.state() == ConnectionState::connected && p.room().phase == RoomPhase::singing &&
           p.room().round && p.room().round->round == round;
}

// Away, whether for a broken line or for what somebody answers, and back in the same song. The
// harness does the bad things when it reads the lines that this writes.
int run_song_with_outage(const std::string &host_url, const std::string &guest_url, int speed_up,
                         const std::vector<std::string> &expected_answers, bool guest_away)
{
    Player host("host"), guest("guest");
    if (speed_up > 1)
    {
        ReturnTimer timer = ReturnTimer::real();
        timer.wait = [real = timer.wait, speed_up](std::int64_t ms, const std::atomic<bool> &stop)
        { real(ms / speed_up, stop); };
        host.set_return_timer(timer);
    }
    int round = 0;
    if (const int failed = begin_song(host, guest, host_url, guest_url, &round))
        return failed;
    say("SINGING");
    CHECK(sing_until({&host, &guest}, round,
                     [&]
                     {
                         return host.state() == ConnectionState::reconnecting &&
                                (!guest_away || guest.state() == ConnectionState::reconnecting);
                     }),
          "noticed the outage");
    say("AWAY");
    const std::int64_t away_ms = steady_now_ms();
    // The last note falls into the outage.
    CHECK(sing_until({&host, &guest}, round, [&] { return steady_now_ms() - away_ms > 1500; }),
          "sang on");
    const bool was_away = host.state() != ConnectionState::connected;
    host.send_done(round, {{1, 9500}});
    if (!guest_away)
        CHECK(wait_until([&] { return !guest.room().find_console(host.my_seat())->online; }),
              "guest sees that the host is away");
    CHECK(
        wait_until([&] { return in_song(host, round) && in_song(guest, round); }, 3 * kPatienceMs),
        "back in the song");
    say("BACK");
    CHECK(wait_until(
              [&]
              {
                  const RoomConsole *seen = guest.room().find_console(host.my_seat());
                  return seen != nullptr && seen->online && seen->state == ConsoleState::done;
              }),
          "`done` from the outage arrived");
    for (const std::string &answer : expected_answers)
        CHECK(std::find(host.answers().begin(), host.answers().end(), answer) !=
                  host.answers().end(),
              "host was told " + answer);
    guest.send_done(round, {{1, 7000}});
    CHECK(wait_until(
              [&] {
                  return host.room().phase == RoomPhase::choosing &&
                         guest.room().phase == RoomPhase::choosing;
              }),
          "song ends for both");
    const auto &last = host.room().last;
    CHECK(last && last->reason == LastReason::sung && last->singers.size() == 2 &&
              last->singers[0].score == 9500 && last->singers[0].done &&
              last->singers[1].score == 7000 && last->singers[1].done,
          "both final scores count");
    if (!was_away)
        say("(back before the last note)");
    host.leave();
    guest.leave();
    say("PASS: back in the same song");
    return 0;
}

// The server's own limits: what somebody sees who wants in. Seats are run_song_with_outage().
int run_too_many_rooms(const std::string &url)
{
    for (int i = 0; i < 12; ++i)
    {
        Player host("creator " + std::to_string(i + 1));
        CHECK(host.create_room(url, {{1, {1, 2, 1}}}), "create");
        CHECK(
            wait_until([&] { return host.has_room() || host.state() == ConnectionState::failed; }),
            "an answer");
        if (host.state() == ConnectionState::failed)
        {
            CHECK(host.last_answer() == "http 429 wait", "refused for too many rooms");
            CHECK(i >= 5, "five rooms a minute are allowed");
            say("PASS: too many rooms");
            return 0;
        }
        host.leave();
    }
    CHECK(false, "twelve rooms in a row were allowed");
}

} // namespace

int main(int argc, char **argv)
{
    const std::vector<std::string> args(argv + 1, argv + argc);
    if (args.size() == 2 && args[0] == "core")
        return run_core_scenarios(args[1]);
    if (args.size() == 2 && args[0] == "rooms")
        return run_too_many_rooms(args[1]);
    // song <host's url> <guest's url> <how much faster to wait> <is the guest cut off, too>
    // [answer]...
    if (args.size() >= 5 && args[0] == "song")
        return run_song_with_outage(args[1], args[2], std::atoi(args[3].c_str()),
                                    {args.begin() + 5, args.end()}, args[4] == "1");
    std::cerr << "usage: see main() in stage_a_client.cpp\n";
    return 2;
}
