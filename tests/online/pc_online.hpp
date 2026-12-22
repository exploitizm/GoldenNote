// GoldenNote - Hands-free two-window PC online room test driver (make test-online).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/app.hpp"
#include "app/screens.hpp"
#include "app/song_library.hpp"
#include "app/song_video.hpp"
#include "client_trace.hpp"
#include "core/save_file.hpp"
#include "fake_mic.hpp"
#include "online/client.hpp"
#include "online/ws_connect_only.hpp"
#include "results_snapshots.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#if !defined(_WIN32)
#include <malloc.h>
#endif
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace hui::pc
{

struct OnlineTestVideo final : app::SongVideo
{
    bool opened = false;
    bool paused = false;
    bool started_recorded = false;
    std::int64_t unpaused_wall_ms = 0;
    // How long the frame took in which the song began: it can't begin more exactly than that.
    std::int64_t frame_begin_ms = 0;
    std::int64_t unpaused_frame_ms = 0;

    void open(const std::string &, double start, int) override
    {
        opened = true;
        paused = false;
        started_recorded = false;
        unpaused_wall_ms = 0;
        clock_s = start;
        state = app::Playback::ready;
        buffering = false;
    }
    void update() override
    {
        if (opened && state == app::Playback::loading)
            state = app::Playback::ready;
    }
    void pause(bool on) override
    {
        if (paused && !on && !started_recorded)
        {
            started_recorded = true;
            unpaused_wall_ms = online::steady_now_ms();
            unpaused_frame_ms = unpaused_wall_ms - frame_begin_ms;
        }
        paused = on;
    }
    void seek(double t) override
    {
        clock_s = t;
    }
    void close() override
    {
        opened = false;
        paused = false;
    }
};

struct OnlineTestConfig
{
    bool active = false;
    std::string role;        // "host", "guest", "late_joiner", "offline", "memcheck"
    std::string server_url;  // ws://127.0.0.1:<port>
    std::string code_file;   // shared file where host writes room code for guest
    std::string report_file; // JSON report output path
    std::string ready_file;  // written by host during preparing for late_joiner
    std::string sing_file;   // written when singing starts (triggers outage relay)
    int rounds = 3;
    int singers = 1;
    bool add_phone_in_room = false;
    int fail_video_round = 0; // 1-based round index to fail video mid-song
    std::string scenario;
};

struct OnlineRoundReport
{
    std::int64_t start_ms = 0;
    std::int64_t start_frame_ms = 0;
    int local_score = 0;
    std::vector<std::pair<std::string, int>> room_scores;
    // While singing: who of the room isn't in the song, and whose scores came from elsewhere.
    std::set<std::string> sat_out;
    std::set<std::string> heard;
    // The others' pitch as this window received it (T-070): song ms -> tenths, -9999 for none.
    std::map<int, int> pitch_heard;
};

// The imitated voices of the pitch test (T-070), by song time: semitones above the notes (all
// at C4 in its song), or nothing. Blocks of half a second; tests/online/run_pc_online.py knows
// the same.
inline std::optional<double> test_voice(char voice, double song_s)
{
    if (song_s < 0)
        return std::nullopt;
    const int block = int(song_s / .5);
    if (voice == 'A')
        return block % 2 ? std::nullopt
                         : std::optional<double>(block / 2 % 3 == 0   ? 0.
                                                 : block / 2 % 3 == 1 ? 2.
                                                                      : -2.);
    if (voice == 'B')
        return block % 3 == 2 ? std::nullopt : std::optional<double>(block % 3 ? 1. : 4.);
    return 0.;
}

inline long read_rss_kb()
{
#if defined(_WIN32)
    return 0;
#else
    return static_cast<long>(mallinfo2().uordblks / 1024);
#endif
}

class OnlineTestDriver final : private audio::MicListener
{
  public:
    OnlineTestVideo video;
    host::FakeMic mic{0, 261.6256}; // C4 = MIDI 60 (chart_pitch 0)
    bool finished = false;
    bool failed = false;
    std::string error;

    explicit OnlineTestDriver(OnlineTestConfig cfg) : cfg_(std::move(cfg))
    {
        // When >= 2 singers are requested, use that many simulated phones (controller yields to
        // phones per D-035). When 1 singer is requested, use the controller mic.
        phone_count_ = cfg_.singers >= 2 ? std::clamp(cfg_.singers, 2, 4) : 0;
    }

    ~OnlineTestDriver()
    {
        if (voice_ != nullptr)
            voice_->set_listener(nullptr);
    }

    void setup(app::App &game)
    {
        game.set_load_covers(false);
        game.set_song_video(&video);
        game.set_mic(&mic);
        if (!cfg_.server_url.empty())
            game.set_online_server(cfg_.server_url);
#if !defined(_WIN32)
        if (const char *tr = std::getenv("ONLINE_WS_TRANSPORT");
            tr != nullptr && std::string_view(tr) == "connect-only")
        {
            if (auto *oc = game.online_client(); oc != nullptr)
                oc->set_ws_factory([]() { return online::make_connect_only_ws_connection(); });
        }
#endif
        voice_ = &app::ResultsSnapshots::voice(game);
        voice_->set_listener(this);
        sync_fake_phones(game, true);
        game.song_library().start();
        if (const char *limit = std::getenv("ONLINE_TEST_LIMIT_S"))
            limit_ms_ = std::int64_t{std::atoi(limit)} * 1000;
        if (const char *v = std::getenv("ONLINE_TEST_VOICE"); v != nullptr && *v != 0)
            voice_kind_ = v[0];
    }

    void record_frame_us(double us, bool singing)
    {
        if (singing)
            sing_frame_us_.push_back(us);
    }

    bool step(app::App &game, float dt)
    {
        using namespace app;
        // The start happens later in the frame whose beginning was noted a step ago.
        video.frame_begin_ms = last_step_ms_;
        last_step_ms_ = online::steady_now_ms();
        trace(game);
        if (!game.song_library().scanned())
            return true;
        if (video.opened && !video.paused && video.state != Playback::failed)
        {
            video.state = Playback::ready;
            video.clock_s += dt;
        }
        sync_fake_phones(game, false);
        singing_now_ = ResultsSnapshots::on(game, kKaraokeScreen);
        if (voice_kind_ != 0)
            sing_and_listen(game);

        const std::int64_t now_ms = online::steady_now_ms();
        if (start_wall_ms_ == 0)
            start_wall_ms_ = now_ms;
        if (now_ms - start_wall_ms_ > limit_ms_)
        {
            fail("timeout (phase=" + std::to_string(phase_) +
                 " round=" + std::to_string(round_idx_) +
                 " phone_seen=" + std::to_string(phone_joined_seen_ ? 1 : 0) +
                 " ready_pressed=" + std::to_string(ready_pressed_ ? 1 : 0) + ")");
            return false;
        }

        if (cfg_.role == "memcheck")
            return step_memcheck(game);
        if (cfg_.role == "offline")
            return step_offline(game);
        return step_online(game);
    }

    void write_report() const
    {
        if (cfg_.report_file.empty())
            return;
        double avg_us = 0.0;
        double p95_us = 0.0;
        if (!sing_frame_us_.empty())
        {
            double sum = 0.0;
            for (double v : sing_frame_us_)
                sum += v;
            avg_us = sum / static_cast<double>(sing_frame_us_.size());
            std::vector<double> sorted = sing_frame_us_;
            std::sort(sorted.begin(), sorted.end());
            p95_us = sorted[static_cast<std::size_t>(sorted.size() * 95 / 100)];
        }
        std::ostringstream out;
        out << "{\n";
        out << "  \"ok\": " << ((finished && !failed) ? "true" : "false") << ",\n";
        out << "  \"error\": \"" << error << "\",\n";
        out << "  \"avg_frame_us\": " << avg_us << ",\n";
        out << "  \"p95_frame_us\": " << p95_us << ",\n";
        out << "  \"rss_after_1_kb\": " << rss_after_1_kb_ << ",\n";
        out << "  \"rss_after_10_kb\": " << rss_after_10_kb_ << ",\n";
        out << "  \"phone_joined_seen\": " << (phone_joined_seen_ ? "true" : "false") << ",\n";
        out << "  \"video_fail_recovered\": " << (video_fail_recovered_ ? "true" : "false")
            << ",\n";
        out << "  \"stayed_in_room\": " << (stayed_in_room_ ? "true" : "false") << ",\n";
        out << "  \"rounds\": [\n";
        for (std::size_t i = 0; i < reports_.size(); ++i)
        {
            const auto &r = reports_[i];
            out << "    {\"start_ms\": " << r.start_ms
                << ", \"start_frame_ms\": " << r.start_frame_ms
                << ", \"local_score\": " << r.local_score << ", \"room_scores\": [";
            for (std::size_t j = 0; j < r.room_scores.size(); ++j)
            {
                if (j > 0)
                    out << ", ";
                out << "[\"" << r.room_scores[j].first << "\", " << r.room_scores[j].second << "]";
            }
            out << "]";
            out << ", \"pitch_heard\": [";
            for (auto it = r.pitch_heard.begin(); it != r.pitch_heard.end(); ++it)
                out << (it == r.pitch_heard.begin() ? "" : ", ") << "[" << it->first << ", "
                    << it->second << "]";
            out << "]";
            for (const auto &[key, names] : {std::pair{"sat_out", &r.sat_out}, {"heard", &r.heard}})
            {
                out << ", \"" << key << "\": [";
                for (auto name = names->begin(); name != names->end(); ++name)
                    out << (name == names->begin() ? "\"" : ", \"") << *name << "\"";
                out << "]";
            }
            out << "}" << (i + 1 < reports_.size() ? "," : "") << "\n";
        }
        out << "  ]\n}\n";
        (void)save::write_atomic(cfg_.report_file, out.str());
    }

  private:
    // One line for everything that changes, and every 5 s if nothing does. So a test that waits
    // too long can tell a window that waits for something from one that stands still.
    void trace(app::App &game)
    {
        constexpr const char *kScreens[] = {"home",    "songs",       "settings", "login",
                                            "karaoke", "setup",       "results",  "calibration",
                                            "join",    "microphones", "online"};
        std::string now = "step " + std::to_string(phase_) + ", song " +
                          std::to_string(round_idx_ + 1) + ", screen ";
        for (std::size_t i = 0; i < std::size(kScreens); ++i)
        {
            if (app::ResultsSnapshots::on(game, i))
                now += kScreens[i];
        }
        if (const auto *oc = game.online_client(); oc != nullptr && !cfg_.server_url.empty())
            now += ", " + online::test::describe(*oc);
        if (ready_pressed_)
            now += ", pressed Ready";
        if (video.state == app::Playback::failed)
            now += ", video failed";
        const std::int64_t at = online::steady_now_ms();
        if (now == traced_ && at - traced_ms_ < 5000)
            return;
        std::printf("[online] %s%s\n", now == traced_ ? "still: " : "", now.c_str());
        std::fflush(stdout);
        traced_ = now;
        traced_ms_ = at;
    }

    // Both windows have seen the results before the next song is proposed. Otherwise the two
    // `room` messages can reach the other one in the same frame, after a pause of the network:
    // the game then shows the new song at once, rightly, and the results we wait for never come.
    std::string seen_file(const char *role, int round) const
    {
        return cfg_.code_file + "." + role + std::to_string(round);
    }
    void note_results_seen() const
    {
        if (!cfg_.code_file.empty())
            (void)save::write_atomic(seen_file(cfg_.role.c_str(), round_idx_), "seen\n");
    }
    bool guest_saw_results() const
    {
        std::string seen;
        return cfg_.role != "host" || cfg_.code_file.empty() || round_idx_ == 0 ||
               save::read_file(seen_file("guest", round_idx_), &seen, 64);
    }

    static void tap(SDL_Keycode key)
    {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = key;
        event.key.down = true;
        SDL_PushEvent(&event);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        SDL_PushEvent(&event);
    }

    // The second singer of the guest, who sits out the first song of scenario "sit-out".
    static bool is_second_out(const online::OnlineClient &oc)
    {
        const auto *guest = oc.room().find_console(2);
        return guest != nullptr && online::sits_out(oc.room(), *guest, 2);
    }
    // The guest says Ready with everybody, then goes back up and turns the second one off. So the
    // others see a choice that changes. True as long as there is something left to do.
    bool still_choosing(const online::OnlineClient &oc)
    {
        if (cfg_.scenario != "sit-out" || round_idx_ != 0)
            return false;
        if (cfg_.role == "host")
            return !is_second_out(oc);
        if (!ready_pressed_)
            return false;
        // From Ready up to Singer 4, 3 and 2; Square, since Cross changes the microphone.
        constexpr SDL_Keycode kKeys[] = {SDLK_UP, SDLK_UP, SDLK_UP, SDLK_Q};
        const auto &singers =
            oc.room().round ? oc.room().round->singers : std::vector<online::RoundSinger>{};
        if (keys_pressed_ == 0 && singers.size() < 3)
            return true;
        if (keys_pressed_ < std::size(kKeys))
            tap(kKeys[keys_pressed_++]);
        return true;
    }
    void note_singers(const online::OnlineClient &oc)
    {
        const auto name = [&](const online::RoomConsole &console, int place)
        {
            for (const auto &singer : console.singers)
                if (singer.place == place)
                    return online::format_name(singer.name, place);
            return std::string("nobody");
        };
        for (const auto &console : oc.room().consoles)
            for (const auto &singer : console.singers)
                if (online::sits_out(oc.room(), console, singer.place))
                    sat_out_.insert(name(console, singer.place));
        for (const auto &singer : oc.remote_singers())
            if (const auto *console = oc.room().find_console(singer.seat))
                heard_.insert(name(*console, singer.place));
    }

    static void push_quit()
    {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
    }

    void fail(const std::string &msg)
    {
        failed = true;
        error = msg;
        std::printf("[online] FAILED: %s\n", msg.c_str());
        std::fflush(stdout);
        push_quit();
    }

    bool step_memcheck(app::App &game)
    {
        auto *oc = game.online_client();
        if (oc == nullptr)
        {
            fail("no online client");
            return false;
        }
        if (mem_state_ == 0)
        {
            std::vector<online::SingerIdentity> singers = {{1, {0, 0, 1}}};
            std::string code;
            if (!cfg_.code_file.empty() && save::read_file(cfg_.code_file, &code, 64))
            {
                while (!code.empty() &&
                       (code.back() == '\n' || code.back() == '\r' || code.back() == ' '))
                    code.pop_back();
            }
            const bool ok = !code.empty() ? oc->join_room(cfg_.server_url, code, singers)
                                          : oc->create_room(cfg_.server_url, singers);
            if (!ok)
            {
                fail("memcheck connect failed");
                return false;
            }
            mem_state_ = 1;
        }
        else if (mem_state_ == 1)
        {
            if (oc->state() == online::ConnectionState::failed)
            {
                fail("memcheck room failed: " + oc->status_message());
                return false;
            }
            if (oc->in_room() && oc->has_room())
            {
                oc->leave();
                ++mem_rooms_done_;
                const long cur_kb = read_rss_kb();
                std::fprintf(stderr, "memcheck room %d: heap=%ld KiB\n", mem_rooms_done_, cur_kb);
                if (mem_rooms_done_ == 1)
                    rss_after_1_kb_ = cur_kb;
                if (mem_rooms_done_ >= 10)
                {
                    rss_after_10_kb_ = cur_kb;
                    finished = true;
                    push_quit();
                    return true;
                }
                mem_state_ = 0;
            }
        }
        return true;
    }

    bool step_offline(app::App &game)
    {
        using namespace app;
        auto on = [&](std::size_t idx) { return ResultsSnapshots::on(game, idx); };
        const auto &songs = game.song_library().library()->songs();
        if (static_cast<int>(songs.size()) < cfg_.rounds)
        {
            fail("not enough songs for offline baseline");
            return false;
        }
        if (round_idx_ >= cfg_.rounds)
        {
            finished = true;
            push_quit();
            return true;
        }
        if (phase_ == 0)
        {
            // Jump directly into SongSetup for song round_idx_.
            if (on(kHomeScreen))
            {
                tap(SDLK_RETURN); // Home -> SongBrowser
                phase_ = 1;
            }
            return true;
        }
        if (phase_ == 1)
        {
            if (!on(kSongBrowserScreen))
                return true;
            if (moves_done_ < round_idx_)
            {
                tap(SDLK_RIGHT);
                ++moves_done_;
                return true;
            }
            tap(SDLK_RETURN); // SongBrowser -> SongSetup
            phase_ = 2;
            return true;
        }
        if (phase_ == 2)
        {
            if (!on(kSongSetupScreen))
                return true;
            tap(SDLK_RETURN); // Start -> Karaoke
            phase_ = 3;
            return true;
        }
        if (phase_ == 3)
        {
            if (on(kKaraokeScreen))
                return true;
            if (on(kResultsScreen))
            {
                const auto &res = ResultsSnapshots::results(game);
                OnlineRoundReport rep;
                rep.start_ms = video.unpaused_wall_ms;
                rep.start_frame_ms = video.unpaused_frame_ms;
                rep.local_score = res.singers.empty() ? 0 : res.singers[0].points.score;
                reports_.push_back(std::move(rep));
                ++round_idx_;
                if (round_idx_ >= cfg_.rounds)
                {
                    finished = true;
                    push_quit();
                    return true;
                }
                // Back to SongBrowser for next song.
                tap(SDLK_ESCAPE);
                phase_ = 1;
                moves_done_ = round_idx_ - 1; // grid keeps focus on previous song
            }
            return true;
        }
        return true;
    }

    void sync_fake_phones(app::App &game, bool force)
    {
        if (!force && phone_count_ == synced_phone_count_)
            return;
        synced_phone_count_ = phone_count_;
        auto &voice = app::ResultsSnapshots::voice(game);
        const std::int64_t now_ns = voice.now_us() * 1000;
        net::ServerStatus st{};
        for (int i = 0; i < phone_count_; ++i)
        {
            auto &p = st.phones[static_cast<std::size_t>(i)];
            p.used = true;
            p.connected = true;
            p.frames = 0;
            p.generation = 1;
            p.delay_ms = 0;
            p.db = -12.0f;
            p.hz = 261.6256f;
            p.last_seen_ns = now_ns;
        }
        voice.sync(st);
    }

    void samples(int, std::span<const float>, std::int64_t first_us, audio::VoiceState) override
    {
        // Called inside VoiceInput::poll() right after poll_phones() clears phone frames,
        // so simulated phone notes survive into KaraokeScreen::update().
        if (!singing_now_ || phone_count_ <= 0 || voice_ == nullptr)
            return;
        const std::int64_t t_ns = first_us * 1000;
        for (int i = 0; i < phone_count_; ++i)
        {
            net::NoteFrame n{};
            n.phone = i;
            n.time_ns = t_ns;
            n.hz = 261.6256f; // C4 = MIDI 60 (chart_pitch 0)
            n.db = -12.0f;
            n.generation = 1;
            voice_->take_note(n);
        }
    }

    std::vector<online::SingerIdentity> build_local_identities(app::App &game) const
    {
        std::vector<online::SingerIdentity> out;
        auto *oc = game.online_client();
        const auto &names = oc ? oc->online_data().names : online::OnlineData{}.names;
        const auto &voice = app::ResultsSnapshots::voice(game);
        for (std::size_t i = 0; i < app::kMaxSingers; ++i)
        {
            if (voice.source(i) != audio::VoiceInput::none)
                out.push_back({static_cast<int>(i) + 1, names[i]});
        }
        if (out.empty())
            out.push_back({1, names[0]});
        return out;
    }

    bool step_online(app::App &game)
    {
        using namespace app;
        auto on = [&](std::size_t idx) { return ResultsSnapshots::on(game, idx); };
        auto *oc = game.online_client();
        if (oc == nullptr)
        {
            fail("no online client");
            return false;
        }
        if (oc->state() == online::ConnectionState::failed)
        {
            fail("online connection failed: " + oc->status_message());
            return false;
        }

        // Phase 0: Navigate Home -> Online -> Turn on -> Create/Join room.
        if (phase_ == 0)
        {
            if (on(kHomeScreen))
            {
                if (nav_step_ == 0)
                {
                    tap(SDLK_DOWN); // Sing -> Online
                    nav_step_ = 1;
                }
                else
                {
                    tap(SDLK_RETURN); // Open OnlineScreen
                    phase_ = 1;
                    nav_step_ = 0;
                }
            }
            return true;
        }
        if (phase_ == 1)
        {
            if (!on(kOnlineScreen))
                return true;
            if (!game.settings().online_enabled)
            {
                tap(SDLK_RETURN); // Privacy disclosure: "Turn on"
                return true;
            }
            if (cfg_.role == "host")
            {
                if (!oc->in_room() && oc->state() == online::ConnectionState::idle)
                {
                    tap(SDLK_RETURN); // Lobby: "Create room"
                    phase_ = 2;
                }
            }
            else if (cfg_.role == "late_joiner")
            {
                // Wait for host to signal that a song is being prepared.
                std::string marker;
                if (cfg_.ready_file.empty() || !save::read_file(cfg_.ready_file, &marker, 64))
                    return true;
                std::string code;
                if (save::read_file(cfg_.code_file, &code, 64))
                {
                    while (!code.empty() &&
                           (code.back() == '\n' || code.back() == '\r' || code.back() == ' '))
                        code.pop_back();
                    if (online::is_valid_room_code(code))
                    {
                        if (!oc->join_room(cfg_.server_url, code, build_local_identities(game)))
                        {
                            fail("late_joiner join_room failed");
                            return false;
                        }
                        phase_ = 2;
                    }
                }
            }
            else
            {
                // Guest waits for host to write the 5-letter room code.
                std::string code;
                if (save::read_file(cfg_.code_file, &code, 64))
                {
                    while (!code.empty() &&
                           (code.back() == '\n' || code.back() == '\r' || code.back() == ' '))
                        code.pop_back();
                    if (online::is_valid_room_code(code))
                    {
                        if (!oc->join_room(cfg_.server_url, code, build_local_identities(game)))
                        {
                            fail("guest join_room failed");
                            return false;
                        }
                        phase_ = 2;
                    }
                }
            }
            return true;
        }

        // Late joiner verification: must stay on OnlineScreen (idle) during preparing.
        if (cfg_.role == "late_joiner")
        {
            if (!oc->in_room() || !oc->has_room())
                return true;
            if (on(kSongSetupScreen))
            {
                fail("late joiner was pushed into SongSetupScreen during preparing");
                return false;
            }
            const auto *me = oc->my_console();
            if (me != nullptr && me->state == online::ConsoleState::idle && on(kOnlineScreen))
            {
                if (late_join_ok_ms_ == 0)
                    late_join_ok_ms_ = online::steady_now_ms();
                if (online::steady_now_ms() - late_join_ok_ms_ >= 600)
                {
                    stayed_in_room_ = true;
                    oc->leave();
                    finished = true;
                    push_quit();
                }
            }
            return true;
        }

        // Phase 2: In room, wait for both consoles to be present.
        if (phase_ == 2)
        {
            if (!oc->in_room() || !oc->has_room())
                return true;
            if (cfg_.role == "host" && !code_written_ && !oc->room_code().empty())
            {
                (void)save::write_atomic(cfg_.code_file, oc->room_code() + "\n");
                code_written_ = true;
            }
            if (oc->room().consoles.size() < 2 || !guest_saw_results())
                return true;

            // Guest adds a simulated phone while in the room (tests update_singers via back).
            if (cfg_.add_phone_in_room && !phone_added_)
            {
                phone_count_ = std::min(4, std::max(phone_count_, 1) + 1);
                sync_fake_phones(game, true);
                phone_added_ = true;
                return true;
            }
            if (cfg_.add_phone_in_room && phone_added_ && !phone_joined_seen_)
            {
                const auto *me = oc->my_console();
                if (me == nullptr || static_cast<int>(me->singers.size()) < phone_count_)
                    return true;
                phone_joined_seen_ = true;
            }
            if (cfg_.role == "host" && cfg_.scenario == "extended" && !phone_joined_seen_)
            {
                // Wait until host sees all 5 singers (2 on host + 3 on guest after phone joins).
                std::size_t total_singers = 0;
                for (const auto &con : oc->room().consoles)
                    total_singers += con.singers.size();
                if (total_singers < 5)
                    return true;
                phone_joined_seen_ = true;
            }

            if (cfg_.role == "host")
            {
                if (on(kOnlineScreen) && oc->room().phase == online::RoomPhase::choosing)
                {
                    tap(SDLK_RETURN); // "Pick a song" -> SongBrowser
                    phase_ = 3;
                }
            }
            else
            {
                phase_ = 4; // Guest waits for SongSetup
            }
            return true;
        }

        // Phase 3 (host only): Pick song `round_idx_` in SongBrowser.
        if (phase_ == 3)
        {
            if (!on(kSongBrowserScreen))
                return true;
            if (moves_done_ < round_idx_)
            {
                tap(SDLK_RIGHT);
                ++moves_done_;
                return true;
            }
            tap(SDLK_RETURN); // Pick song for room
            phase_ = 4;
            return true;
        }

        // Phase 4: SongSetup -> confirm Ready, wait for KaraokeScreen.
        if (phase_ == 4)
        {
            if (cfg_.role == "host" && !cfg_.ready_file.empty() && round_idx_ + 1 == 2 &&
                oc->room().phase == online::RoomPhase::preparing)
            {
                if (!ready_file_written_)
                {
                    (void)save::write_atomic(cfg_.ready_file, "preparing\n");
                    ready_file_written_ = true;
                    late_wait_start_ms_ = online::steady_now_ms();
                }
                // Give the 3rd window a moment to join while the song is prepared.
                if (oc->room().consoles.size() < 3 &&
                    online::steady_now_ms() - late_wait_start_ms_ < 2500)
                {
                    return true;
                }
            }
            if (on(kSongSetupScreen) && still_choosing(*oc))
                return true;
            if (on(kSongSetupScreen) && !ready_pressed_)
            {
                tap(SDLK_RETURN); // Confirm "Ready"
                ready_pressed_ = true;
                return true;
            }
            if (on(kKaraokeScreen))
            {
                ready_pressed_ = false;
                video_failed_triggered_ = false;
                if (!cfg_.sing_file.empty() && round_idx_ == 0 && !sing_file_written_)
                {
                    (void)save::write_atomic(cfg_.sing_file, "singing\n");
                    sing_file_written_ = true;
                }
                phase_ = 5;
            }
            return true;
        }

        // Phase 5: Singing -> wait for ResultsScreen (or room recovery after video fail).
        if (phase_ == 5)
        {
            if (on(kKaraokeScreen))
            {
                note_singers(*oc);
                if (cfg_.fail_video_round == round_idx_ + 1 && !video_failed_triggered_ &&
                    video.clock_s >= 1.0)
                {
                    video.state = Playback::failed;
                    video.detail = "Simulated video failure";
                    video_failed_triggered_ = true;
                }
                return true;
            }
            if (video_failed_triggered_ && on(kOnlineScreen))
            {
                if (oc->room().phase != online::RoomPhase::choosing || !oc->room().last)
                    return true;
                video_fail_recovered_ = true;
                OnlineRoundReport rep;
                rep.start_ms = video.unpaused_wall_ms;
                rep.start_frame_ms = video.unpaused_frame_ms;
                rep.local_score = 0;
                reports_.push_back(std::move(rep));
                ++round_idx_;
                note_results_seen();
                if (round_idx_ >= cfg_.rounds)
                {
                    oc->leave();
                    finished = true;
                    push_quit();
                    return true;
                }
                phase_ = 2;
                moves_done_ = round_idx_ - 1;
                return true;
            }
            if (on(kResultsScreen) || (on(kSongSetupScreen) && oc->room().last))
            {
                // Wait until room.last is populated (and if still on ResultsScreen, wait for
                // room to return to choosing unless host already moved to preparing next round).
                if (!oc->room().last ||
                    (on(kResultsScreen) && oc->room().phase != online::RoomPhase::choosing))
                    return true;
                if (video_failed_triggered_)
                    video_fail_recovered_ = true;
                const auto &res = ResultsSnapshots::results(game);
                OnlineRoundReport rep;
                rep.start_ms = video.unpaused_wall_ms;
                rep.start_frame_ms = video.unpaused_frame_ms;
                rep.local_score = res.singers.empty() ? 0 : res.singers[0].points.score;
                if (!res.online.empty())
                {
                    for (const auto &e : res.online)
                        rep.room_scores.push_back({e.name, e.score});
                }
                else
                {
                    std::vector<std::pair<std::string, int>> rows;
                    for (const auto &e : oc->room().last->singers)
                        rows.push_back({online::format_name(e.name, e.place), e.score});
                    std::stable_sort(rows.begin(), rows.end(),
                                     [](const auto &a, const auto &b)
                                     {
                                         if (a.second != b.second)
                                             return a.second > b.second;
                                         return a.first < b.first;
                                     });
                    rep.room_scores = std::move(rows);
                }
                rep.sat_out = std::exchange(sat_out_, {});
                rep.heard = std::exchange(heard_, {});
                rep.pitch_heard = std::exchange(pitch_heard_, {});
                reports_.push_back(std::move(rep));
                ++round_idx_;
                note_results_seen();
                if (on(kResultsScreen))
                    tap(SDLK_RETURN); // Back to room (kOnlineScreen)
                if (round_idx_ >= cfg_.rounds)
                {
                    oc->leave();
                    finished = true;
                    push_quit();
                    return true;
                }
                phase_ = on(kSongSetupScreen) ? 4 : 2;
                moves_done_ = round_idx_ - 1;
            }
            return true;
        }
        return true;
    }

    OnlineTestConfig cfg_;
    audio::VoiceInput *voice_ = nullptr;
    bool singing_now_ = false;
    char voice_kind_ = 0;
    std::map<int, int> pitch_heard_;
    // Sings the window's voice at the song's moment the singer hears now (the round trip
    // earlier), and keeps every piece of the others' pitch that has come.
    void sing_and_listen(app::App &game)
    {
        if (!singing_now_ || !video.opened || video.paused)
        {
            mic.set_frequency(0);
            return;
        }
        const double heard_s =
            video.clock_s - app::ResultsSnapshots::settings(game).round_trip_ms * .001;
        const auto v = test_voice(voice_kind_, heard_s);
        mic.set_frequency(v ? 261.6256 * std::pow(2., *v / 12) : 0.);
        if (auto *oc = game.online_client())
            for (const auto &singer : oc->remote_singers())
                singer.pitch.each(0, 2'000'000, [&](int t, std::optional<int> tenths)
                                  { pitch_heard_[t] = tenths.value_or(-9999); });
    }
    int phase_ = 0;
    int nav_step_ = 0;
    int round_idx_ = 0;
    int moves_done_ = 0;
    int phone_count_ = 0;
    int synced_phone_count_ = -1;
    bool code_written_ = false;
    bool ready_pressed_ = false;
    std::size_t keys_pressed_ = 0; // in still_choosing()
    std::set<std::string> sat_out_;
    std::set<std::string> heard_;
    bool phone_added_ = false;
    bool phone_joined_seen_ = false;
    bool ready_file_written_ = false;
    bool sing_file_written_ = false;
    bool video_failed_triggered_ = false;
    bool video_fail_recovered_ = false;
    bool stayed_in_room_ = false;
    std::int64_t late_wait_start_ms_ = 0;
    std::int64_t late_join_ok_ms_ = 0;
    int mem_state_ = 0;
    int mem_rooms_done_ = 0;
    long rss_after_1_kb_ = 0;
    long rss_after_10_kb_ = 0;
    std::int64_t start_wall_ms_ = 0;
    std::int64_t last_step_ms_ = 0;
    std::int64_t limit_ms_ = 120000;
    std::string traced_;
    std::int64_t traced_ms_ = 0;
    std::vector<OnlineRoundReport> reports_;
    std::vector<double> sing_frame_us_;
};

} // namespace hui::pc
