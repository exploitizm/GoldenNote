// GoldenNote - Online room client: single-owner WS thread, reconnect, clock sync and live state.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "karaoke/library.hpp"
#include "online/clock.hpp"
#include "online/names.hpp"
#include "online/protocol.hpp"
#include "online/returning.hpp"
#include "online/storage.hpp"
#include "online/ws.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#if defined(__PS4__)
#include <pthread.h>
#endif
#include <string>
#include <thread>
#include <vector>

namespace hui::app
{
struct OnlineSnapshots;
}

namespace hui::online
{

enum class ConnectionState
{
    idle,
    connecting,
    connected,
    reconnecting,
    failed,
};

// What another singer of the room sang, by song time and not by arrival (`pitch` in
// server/PROTOCOL.md): pieces may come late, twice or not at all, and none disturbs another.
// The last few seconds only, in fixed arrays: nothing is allocated while singing.
class RemotePitch
{
  public:
    static constexpr int kStepMs = 50;
    static constexpr std::size_t kSlots = 64; // 3.2 s
    static constexpr std::int16_t kNone = INT16_MIN;
    static constexpr std::int32_t kEmpty = INT32_MIN;

    void clear();
    // A `live`'s pitch: every 50 ms, the last one at `pos_ms`; nothing where nobody sang.
    void add(int pos_ms, std::span<const std::optional<int>> pitch);
    // Whether this singer's game sends pitch at all (older versions don't).
    bool any() const
    {
        return newest_ != kEmpty;
    }
    // The latest song time anything is known for.
    std::int32_t newest_ms() const
    {
        return newest_;
    }
    // Calls `visit(t_ms, tenths)` for every known moment from `from_ms` to `to_ms`, oldest
    // first; `tenths` is nullopt where nobody sang. Unknown moments are skipped.
    template <class Visit> void each(int from_ms, int to_ms, Visit &&visit) const
    {
        if (newest_ == kEmpty)
            return;
        // Nothing is known after the newest moment: the last slots looked at end there.
        to_ms = std::min(to_ms, int(newest_));
        if (to_ms < from_ms)
            return;
        auto first = floor_slot(from_ms), last = floor_slot(to_ms);
        if (last - first >= std::int64_t(kSlots))
            first = last - std::int64_t(kSlots) + 1;
        for (auto n = first; n <= last; ++n)
        {
            const auto i = index(n);
            const auto t = time_[i];
            if (t == kEmpty || floor_slot(t) != n || t < from_ms || t > to_ms)
                continue;
            visit(int(t),
                  tenths_[i] == kNone ? std::optional<int>{} : std::optional<int>{tenths_[i]});
        }
    }

  private:
    static std::int64_t floor_slot(std::int64_t t)
    {
        return t >= 0 ? t / kStepMs : -((-t + kStepMs - 1) / kStepMs);
    }
    static std::size_t index(std::int64_t slot)
    {
        return std::size_t(((slot % std::int64_t(kSlots)) + std::int64_t(kSlots)) %
                           std::int64_t(kSlots));
    }
    std::array<std::int32_t, kSlots> time_ = filled();
    std::array<std::int16_t, kSlots> tenths_{};
    std::int32_t newest_ = kEmpty;
    static std::array<std::int32_t, kSlots> filled()
    {
        std::array<std::int32_t, kSlots> a{};
        a.fill(kEmpty);
        return a;
    }
};

// How far behind the song another singer's line is drawn. Pieces come every half second and on
// their way, so it is drawn a little later than the latest of them takes to come, and the delay
// changes only slowly: the line grows evenly and never jumps.
class LineDelay
{
  public:
    static constexpr double kStart = 1.0, kLeast = .6, kMost = 2.0;
    static constexpr double kMargin = .12; // over the latest piece's way
    static constexpr double kForget = .04; // the worst way is forgotten this fast, s per s
    static constexpr double kSlew = .12;   // the delay moves at most this fast, s per s

    void reset()
    {
        *this = {};
    }
    // `lag_s`: how far the newest known moment lies behind the song now; nothing while the
    // singer's console is quiet (stalled, away), which says nothing about the way.
    void update(double dt, std::optional<double> lag_s);
    double seconds() const
    {
        return seconds_;
    }

  private:
    double seconds_ = kStart;
    double worst_ = 0;
    bool known_ = false;
};

// Plans the `live` messages of one round. The pitch in a message goes on exactly where the last
// sent one ended: a message that never left (replaced by a newer one, or lost with the
// connection) is made up by the next. More than 16 missing go first in a message of their own,
// with the scores already sent, as the protocol allows at most 16 per message.
class LivePitchSender
{
  public:
    struct Draft
    {
        int round = 0;
        int n = 0; // n - 1 is free for a message that catches up
        int pos_ms = 0;
        LivePlaybackState state = LivePlaybackState::playing;
        // Each singer's pitch holds up to 32 values, the last one at pos_ms.
        std::vector<LiveSingerOut> singers;
    };
    struct Message
    {
        std::string text;
        int round = 0;
        std::int64_t last_slot = 0; // of its pitch; meaningless when has_pitch is false
        bool has_pitch = false;
        std::vector<std::pair<int, int>> scores; // place, score
    };
    static constexpr std::size_t kMostPerMessage = 16;
    static constexpr std::size_t kMostKept = 32;

    void reset()
    {
        *this = {};
    }
    // Oldest first; nothing if the draft can't be written.
    std::vector<Message> plan(const Draft &draft) const;
    // After `message` left.
    void sent(const Message &message);

  private:
    int round_ = 0;
    std::int64_t last_slot_ = INT64_MIN;
    std::vector<std::pair<int, int>> scores_;
};

struct RemoteSingerState
{
    int seat = 0;
    int place = 0;
    int score = 0;
    int pos_ms = 0;
    LivePlaybackState playback = LivePlaybackState::playing;
    std::int64_t last_heard_ms = 0;
    bool has_live = false;
    RemotePitch pitch;
};

struct RankingEntry
{
    int seat = 0;
    int place = 0;
    int local_index = -1; // 0..3 for own singers, -1 for remote
    std::string name;
    int score = 0;
    int compared_pos_ms = 0;
    bool grey = false; // no live for >= 3 s or console offline
    int rank = 1;
};

// Bounded history of (pos_ms, score) for one local singer so remote scores can be compared
// at the remote singer's exact song position (server/PROTOCOL.md).
class LocalScoreHistory
{
  public:
    void clear()
    {
        samples_.clear();
    }
    void record(int pos_ms, int score);
    int score_at(int pos_ms, int fallback_score) const;

  private:
    struct Sample
    {
        int pos_ms = 0;
        int score = 0;
    };
    std::vector<Sample> samples_;
};

// Verifies `fingerprint` is in `library` and actually parses without fatal errors.
const karaoke::SongInfo *find_verified_song(const karaoke::Library &library,
                                            std::string_view fingerprint, karaoke::FileSystem &fs);

// Exact server rule (server/src/room.ts startByHost): host may send `start` early only when
// the host's own seat is `ready` AND either no online console is still `asked`/`have`, or the
// 20 s `early` deadline has passed.
bool host_can_start_early(const RoomSnapshot &room, int my_seat, bool has_clock_offset,
                          std::int64_t clock_offset_ms, std::int64_t now_local_ms);

class OnlineClient
{
    friend struct hui::app::OnlineSnapshots;

  public:
    using WsFactory = std::function<std::unique_ptr<WsConnection>()>;

    explicit OnlineClient(WsFactory factory = {});
    ~OnlineClient();

    OnlineClient(const OnlineClient &) = delete;
    OnlineClient &operator=(const OnlineClient &) = delete;

    void set_data_root(std::string data_root);
    void set_game_version(std::string game_version);
    void set_scoring_version(int scoring_version);
    void set_ws_factory(WsFactory factory);
    // For tests: how time passes between two tries to return. Before the first room.
    void set_return_timer(ReturnTimer timer);

    // Single owner of OnlineData (names + saved room on disk and in memory).
    const OnlineData &online_data() const
    {
        return data_;
    }
    void ensure_singer_names(std::uint64_t *rng_state);
    void reroll_names(std::uint64_t *rng_state);
    void clear_all_data(std::uint64_t *rng_state);

    // Starts creating a new room or joining an existing room.
    // Returns false if the server URL or room code is invalid.
    bool create_room(std::string_view server_url, const std::vector<SingerIdentity> &singers);
    bool join_room(std::string_view server_url, std::string_view code,
                   const std::vector<SingerIdentity> &singers,
                   const std::optional<BackSeat> &back = std::nullopt);
    // Updates this console's singer roster while the room is choosing by returning with `back`.
    bool update_singers(const std::vector<SingerIdentity> &singers);

    // Cleanly leaves the room (`leave` message), clears saved room seat, never blocks frame thread.
    void leave();

    // Stops the worker without sending `leave` (keeps saved room seat for returning later);
    // joins worker threads for clean app shutdown.
    void stop_keep_seat();

    // Drains inbound events from the worker thread; call once per frame on the frame thread.
    void poll();

    // ---- Outbound room actions (frame thread, non-blocking) ----
    void send_song(std::string_view fingerprint);
    void send_have(int round, bool have);
    void send_ready(int round, const std::vector<SingerChoice> &singers);
    void send_start(int round);
    void send_cancel(int round);
    // Each singer's `pitch` may hold up to 32 values, the last one at `pos_ms`: the client sends
    // each of them once, also when a message is lost on the way (LivePitchSender).
    void send_live(int round, int pos_ms, LivePlaybackState state,
                   const std::vector<LiveSingerOut> &singers);
    void send_done(int round, const std::vector<std::pair<int, int>> &place_scores);
    void send_give_up(int round);
    void trigger_clock_sync();

    // ---- Frame-thread state accessors ----
    ConnectionState state() const
    {
        return state_;
    }
    bool in_room() const
    {
        return state_ == ConnectionState::connected || state_ == ConnectionState::reconnecting;
    }
    const std::string &room_code() const
    {
        return room_code_;
    }
    int my_seat() const
    {
        return my_seat_;
    }
    bool is_host() const
    {
        return has_room_ && my_seat_ > 0 && room_.host == my_seat_;
    }
    bool has_room() const
    {
        return has_room_;
    }
    const RoomSnapshot &room() const
    {
        return room_;
    }
    const RoomConsole *my_console() const
    {
        return has_room_ ? room_.find_console(my_seat_) : nullptr;
    }
    const std::string &status_message() const
    {
        return status_message_;
    }
    // While returning: why, and how long until the next try.
    std::string reconnect_text(std::int64_t now_ms) const;
    std::string take_notice(); // transient non-final error message, cleared on read
    std::uint64_t ready_rejected_revision() const
    {
        return ready_rejected_revision_;
    }
    // Why the last connection ended or wasn't let in, for logs and tests ("http 429 wait",
    // "close 4013", "connect"). Never holds a room code or a secret.
    const std::string &last_answer() const
    {
        return last_answer_;
    }
    int last_close_code() const
    {
        return last_close_code_;
    }
    bool was_replaced() const
    {
        return was_replaced_;
    }
    bool has_clock_offset() const
    {
        return clock_has_offset_;
    }
    std::int64_t clock_offset_ms() const
    {
        return clock_offset_ms_;
    }
    std::int64_t local_start_time_ms() const;

    // Live remote state & fair same-position ranking.
    void reset_round_live();
    void record_local_score(int place, int pos_ms, int score);
    const std::vector<RemoteSingerState> &remote_singers() const
    {
        return remote_singers_;
    }
    bool is_remote_grey(int seat, std::int64_t now_ms) const;
    std::vector<RankingEntry>
    build_ranking(std::int64_t now_ms, int local_pos_ms,
                  const std::array<int, kMaxLocalSingers> &local_scores,
                  const std::array<bool, kMaxLocalSingers> &local_active,
                  const std::array<std::string, kMaxLocalSingers> &local_names) const;

    // Saved room seat (never logged).
    std::optional<SavedRoom> saved_room() const;

  private:
    struct WorkerConfig
    {
        std::string ws_base;
        bool is_create = false;
        std::string code;
        std::string game_version;
        int scoring_version = 1;
        std::vector<SingerIdentity> singers;
        std::optional<BackSeat> back;
        // Those the room has for this seat, if `singers` are too many.
        std::vector<SingerIdentity> known_singers;
    };

    enum class EventKind
    {
        connecting,
        welcome,
        room,
        live,
        clock_offset,
        non_final_error,
        reconnecting,
        closed_final,
    };

    struct DecisiveCmd
    {
        std::string kind;
        int round = 0;
        std::string payload;
        std::int64_t since_ms = 0;
    };

    using PendingLive = LivePitchSender::Draft;

    struct WorkerSession
    {
        std::uint64_t id = 0;
        std::atomic<bool> stop{false};
        std::atomic<bool> send_leave{false};
        std::atomic<bool> want_clock_sync{false};
        std::atomic<bool> done{false};
        std::mutex tx_mutex;
        std::deque<DecisiveCmd> tx_decisive;
        std::optional<PendingLive> pending_live;
        int current_round = 0;
    };

#if defined(__PS4__)
    // pthread_create with a 1 MiB stack for mbedTLS + libcurl on PS4; std::thread
    // cannot size its stack.
    class WorkerThread
    {
      public:
        WorkerThread() = default;
        WorkerThread(WorkerThread &&other) noexcept
            : handle_(other.handle_), joinable_(other.joinable_)
        {
            other.joinable_ = false;
        }
        WorkerThread &operator=(WorkerThread &&other) noexcept
        {
            if (this != &other)
            {
                if (joinable_)
                    (void)pthread_join(handle_, nullptr);
                handle_ = other.handle_;
                joinable_ = other.joinable_;
                other.joinable_ = false;
            }
            return *this;
        }
        WorkerThread(const WorkerThread &) = delete;
        WorkerThread &operator=(const WorkerThread &) = delete;
        ~WorkerThread()
        {
            if (joinable_)
                (void)pthread_join(handle_, nullptr);
        }

        bool joinable() const
        {
            return joinable_;
        }
        void join()
        {
            if (joinable_)
            {
                (void)pthread_join(handle_, nullptr);
                joinable_ = false;
            }
        }
        bool start(void *(*entry)(void *), void *arg);

      private:
        pthread_t handle_{};
        bool joinable_ = false;
    };
#else
    using WorkerThread = std::thread;
#endif

    struct RetiredWorker
    {
        std::shared_ptr<WorkerSession> session;
        WorkerThread thread;
    };

    struct WorkerEvent
    {
        std::uint64_t session_id = 0;
        EventKind kind = EventKind::connecting;
        WelcomeMsg welcome;
        RoomSnapshot room;
        LiveInMsg live;
        std::int64_t clock_offset_ms = 0;
        std::int64_t event_now_ms = 0;
        ErrorMsg error;
        std::string message;
        std::string answer;
        std::int64_t retry_at_ms = 0;
        int close_code = 0;
        bool replaced = false;
        bool clear_saved = false;
    };

    void start_worker(WorkerConfig cfg, bool preserve_room_state = false);
    void retire_active_worker(bool send_leave_first, bool wait_join);
    void reap_retired(bool wait_all);
    void worker_main(std::shared_ptr<WorkerSession> session, WorkerConfig cfg);
    void enqueue_decisive(std::string kind, int round, std::string payload);
    void enqueue_live(PendingLive draft);
    void push_event(std::uint64_t session_id, WorkerEvent ev);
    void clear_round_intents();

    WsFactory factory_;
    ReturnTimer return_timer_ = ReturnTimer::real();
    std::string data_root_;
    std::string game_version_ = "0.1.0";
    int scoring_version_ = 1;
    std::string last_ws_base_;
    OnlineData data_;

    // Worker synchronization: rx_mutex_ protects rx_; session->tx_mutex protects outbound queues.
    std::mutex rx_mutex_;
    std::deque<WorkerEvent> rx_;
    std::uint64_t next_session_id_ = 1;
    std::uint64_t active_session_id_ = 0;
    std::shared_ptr<WorkerSession> active_session_;
    WorkerThread active_thread_;
    std::vector<RetiredWorker> retired_;

    // Frame-thread state.
    ConnectionState state_ = ConnectionState::idle;
    std::string room_code_;
    int my_seat_ = 0;
    std::string my_secret_;
    int live_n_ = 0;
    int active_round_ = 0;
    bool has_room_ = false;
    RoomSnapshot room_;
    std::string status_message_;
    std::int64_t retry_at_ms_ = 0;
    std::string notice_;
    std::uint64_t ready_rejected_revision_ = 0;
    std::string last_answer_;
    int last_close_code_ = 0;
    bool was_replaced_ = false;
    bool clock_has_offset_ = false;
    std::int64_t clock_offset_ms_ = 0;
    std::vector<RemoteSingerState> remote_singers_;
    std::array<LocalScoreHistory, kMaxLocalSingers> local_history_;

    // Decisive intents for the current round, re-sent if a post-outage room snapshot shows
    // they did not arrive.
    bool returned_ = false; // no `room` since the last `welcome`
    std::optional<std::pair<int, bool>> intent_have_;
    std::optional<std::pair<int, std::vector<SingerChoice>>> intent_ready_;
    std::optional<std::pair<int, std::vector<std::pair<int, int>>>> intent_done_;
    std::optional<int> intent_give_up_;
    std::vector<SingerIdentity> pending_singers_;
};

} // namespace hui::online
