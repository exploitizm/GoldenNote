// GoldenNote - Online room client: single-owner WS thread, reconnect, clock sync and live state.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "online/client.hpp"

#include "karaoke/chart.hpp"
#include "karaoke/scoring.hpp"

#include <algorithm>
#include <chrono>

namespace hui::online
{

namespace
{

constexpr std::size_t kMaxTxQueue = 64;
constexpr std::size_t kMaxRxQueue = 256;
constexpr std::int64_t kHelloTimeoutMs = 10000;
constexpr std::int64_t kPingIntervalMs = 20000;
constexpr std::int64_t kDeadConnectionMs = 45000;
constexpr std::int64_t kRemoteGreyMs = 3000;
// `ready` waits for the clock, but not for ever: a little more than the two tries of 3 s that a
// connection that still works needs at most.
constexpr std::int64_t kReadyWaitsMs = 7000;

std::string http_answer(const WsOpenResult &open)
{
    if (open.http_status == 0)
        return open.transport_err;
    std::string out = "http " + std::to_string(open.http_status);
    // Only a plain word: the header may come from anybody on the way.
    const auto is_plain = [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; };
    if (!open.room_error.empty() &&
        std::all_of(open.room_error.begin(), open.room_error.end(), is_plain))
        out += " " + open.room_error;
    return out;
}

int final_close_code(std::string_view error)
{
    constexpr std::pair<std::string_view, int> kCodes[] = {
        {"malformed", 4000}, {"too_big", 4001},  {"too_fast", 4002}, {"hello", 4003},
        {"protocol", 4004},  {"game", 4005},     {"scoring", 4006},  {"full", 4007},
        {"back", 4008},      {"replaced", 4009}, {"silent", 4010},   {"idle", 4011},
        {"limit", 4012}};
    for (const auto &[name, code] : kCodes)
    {
        if (name == error)
            return code;
    }
    return 4013; // an unknown final error counts as broken
}

} // namespace

void LocalScoreHistory::record(int pos_ms, int score)
{
    if (!samples_.empty() && pos_ms <= samples_.back().pos_ms)
    {
        if (pos_ms == samples_.back().pos_ms && score > samples_.back().score)
            samples_.back().score = score;
        return;
    }
    // Keep at most 1 sample every 100 ms; cap at 4096 entries (~6.8 minutes).
    if (!samples_.empty() && pos_ms - samples_.back().pos_ms < 100)
        return;
    if (samples_.size() >= 4096)
        samples_.erase(samples_.begin());
    samples_.push_back({pos_ms, score});
}

int LocalScoreHistory::score_at(int pos_ms, int fallback_score) const
{
    if (samples_.empty())
        return fallback_score;
    if (pos_ms <= samples_.front().pos_ms)
        return samples_.front().score;
    if (pos_ms >= samples_.back().pos_ms)
        return samples_.back().score;
    auto it = std::lower_bound(samples_.begin(), samples_.end(), pos_ms,
                               [](const Sample &s, int p) { return s.pos_ms < p; });
    if (it == samples_.begin())
        return it->score;
    if (it == samples_.end())
        return samples_.back().score;
    const Sample &b = *it;
    const Sample &a = *(it - 1);
    if (b.pos_ms == a.pos_ms)
        return b.score;
    const double t =
        static_cast<double>(pos_ms - a.pos_ms) / static_cast<double>(b.pos_ms - a.pos_ms);
    return static_cast<int>(a.score + t * (b.score - a.score));
}

const karaoke::SongInfo *find_verified_song(const karaoke::Library &library,
                                            std::string_view fingerprint, karaoke::FileSystem &fs)
{
    const karaoke::SongInfo *info = library.find_fingerprint(fingerprint);
    if (info == nullptr)
        return nullptr;
    const std::string path = library.full_path(*info);
    std::string bytes;
    if (!fs.read_file(path, 1u << 20, bytes))
        return nullptr;
    const karaoke::Chart parsed = karaoke::parse_chart(bytes);
    if (parsed.has_fatal())
        return nullptr;
    return info;
}

bool host_can_start_early(const RoomSnapshot &room, int my_seat, bool has_clock_offset,
                          std::int64_t clock_offset_ms, std::int64_t now_local_ms)
{
    if (room.phase != RoomPhase::preparing || !room.round.has_value() || room.host != my_seat)
        return false;
    const RoomConsole *me = room.find_console(my_seat);
    if (me == nullptr || me->state != ConsoleState::ready)
        return false;
    bool any_online_waiting = false;
    for (const RoomConsole &seat : room.consoles)
    {
        if (seat.online && (seat.state == ConsoleState::asked || seat.state == ConsoleState::have))
        {
            any_online_waiting = true;
            break;
        }
    }
    if (!any_online_waiting)
        return true;
    if (!room.round->early.has_value() || !has_clock_offset)
        return false;
    return (now_local_ms + clock_offset_ms) >= *room.round->early;
}

OnlineClient::OnlineClient(WsFactory factory)
    : factory_(std::move(factory)), scoring_version_(karaoke::kScoringVersion)
{
    if (!factory_)
        factory_ = []() { return make_ws_connection(); };
}

OnlineClient::~OnlineClient()
{
    retire_active_worker(false, true);
    reap_retired(true);
}

namespace
{
// Whether the room has exactly these choices for a seat.
bool has_choices(const RoomSnapshot &room, int seat, const std::vector<SingerChoice> &choices)
{
    std::vector<SingerChoice> known;
    for (const RoundSinger &s : room.round->singers)
        if (s.seat == seat)
            known.push_back({s.place, s.part, s.difficulty});
    return known == choices;
}
} // namespace

void OnlineClient::set_data_root(std::string data_root)
{
    data_root_ = std::move(data_root);
    data_ = data_root_.empty() ? OnlineData{} : load_online_data(data_root_);
}

void OnlineClient::set_game_version(std::string game_version)
{
    game_version_ = normalize_game_version(game_version);
}

void OnlineClient::set_scoring_version(int scoring_version)
{
    scoring_version_ = scoring_version;
}

void OnlineClient::set_ws_factory(WsFactory factory)
{
    factory_ = std::move(factory);
}

void OnlineClient::set_return_timer(ReturnTimer timer)
{
    return_timer_ = std::move(timer);
}

void OnlineClient::ensure_singer_names(std::uint64_t *rng_state)
{
    if (ensure_names(data_, rng_state) && !data_root_.empty())
        (void)save_online_data(data_root_, data_);
}

void OnlineClient::reroll_names(std::uint64_t *rng_state)
{
    for (std::size_t i = 0; i < kMaxLocalSingers; ++i)
        data_.names[i] = make_random_name(rng_state, &data_.names[i]);
    data_.has_names = true;
    if (!data_root_.empty())
        (void)save_online_data(data_root_, data_);
}

void OnlineClient::clear_all_data(std::uint64_t *rng_state)
{
    leave();
    if (!data_root_.empty())
        delete_online_data(data_root_);
    data_ = OnlineData{};
    if (rng_state != nullptr)
        ensure_names(data_, rng_state);
}

bool OnlineClient::create_room(std::string_view server_url,
                               const std::vector<SingerIdentity> &singers)
{
    const auto parsed = parse_server_url(server_url);
    if (!parsed || singers.empty() || singers.size() > kMaxLocalSingers)
    {
        state_ = ConnectionState::failed;
        status_message_ = "Invalid online server address.";
        return false;
    }
    retire_active_worker(false, false);
    last_ws_base_ = parsed->ws_base;
    WorkerConfig cfg;
    cfg.ws_base = parsed->ws_base;
    cfg.is_create = true;
    cfg.game_version = game_version_;
    cfg.scoring_version = scoring_version_;
    cfg.singers = singers;
    pending_singers_ = singers;
    start_worker(std::move(cfg), false);
    return true;
}

bool OnlineClient::join_room(std::string_view server_url, std::string_view code,
                             const std::vector<SingerIdentity> &singers,
                             const std::optional<BackSeat> &back)
{
    const auto parsed = parse_server_url(server_url);
    if (!parsed || !is_valid_room_code(code) || singers.empty() ||
        singers.size() > kMaxLocalSingers)
    {
        state_ = ConnectionState::failed;
        status_message_ =
            !parsed ? "Invalid online server address." : "Invalid room code. Use five letters.";
        return false;
    }
    retire_active_worker(false, false);
    last_ws_base_ = parsed->ws_base;
    WorkerConfig cfg;
    cfg.ws_base = parsed->ws_base;
    cfg.is_create = false;
    cfg.code = std::string(code);
    cfg.game_version = game_version_;
    cfg.scoring_version = scoring_version_;
    cfg.singers = singers;
    cfg.back = back;
    pending_singers_ = singers;
    start_worker(std::move(cfg), false);
    return true;
}

bool OnlineClient::update_singers(const std::vector<SingerIdentity> &singers)
{
    if (!in_room() || !has_room() || room_.phase != RoomPhase::choosing || last_ws_base_.empty() ||
        !is_valid_room_code(room_code_) || my_seat_ < 1 || my_secret_.empty() || singers.empty() ||
        singers.size() > kMaxLocalSingers)
        return false;
    if (singers == pending_singers_)
        return true;
    if (const RoomConsole *me = my_console(); me != nullptr && me->singers == singers)
        return true;

    retire_active_worker(false, false);
    WorkerConfig cfg;
    cfg.ws_base = last_ws_base_;
    cfg.is_create = false;
    cfg.code = room_code_;
    cfg.game_version = game_version_;
    cfg.scoring_version = scoring_version_;
    cfg.singers = singers;
    cfg.back = BackSeat{my_seat_, my_secret_};
    if (const RoomConsole *me = my_console())
        cfg.known_singers = me->singers;
    pending_singers_ = singers;
    start_worker(std::move(cfg), true);
    return true;
}

void OnlineClient::leave()
{
    // Non-blocking on the frame thread: the retired worker sends `leave` and closes on its own
    // thread and is joined once finished (or in ~OnlineClient / stop_keep_seat).
    retire_active_worker(true, false);
    state_ = ConnectionState::idle;
    room_code_.clear();
    my_seat_ = 0;
    my_secret_.clear();
    has_room_ = false;
    room_ = {};
    status_message_.clear();
    notice_.clear();
    clear_round_intents();
    reset_round_live();
    pending_singers_.clear();
    data_.room.reset();
    if (!data_root_.empty())
        (void)save_online_data(data_root_, data_);
}

void OnlineClient::stop_keep_seat()
{
    retire_active_worker(false, true);
    reap_retired(true);
    state_ = ConnectionState::idle;
}

void OnlineClient::clear_round_intents()
{
    intent_have_.reset();
    intent_ready_.reset();
    intent_done_.reset();
    intent_give_up_.reset();
}

#if defined(__PS4__)
bool OnlineClient::WorkerThread::start(void *(*entry)(void *), void *arg)
{
    constexpr std::size_t kOnlineWorkerStack = 1u << 20; // 1 MiB for mbedTLS + libcurl
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0)
        return false;
    (void)pthread_attr_setstacksize(&attr, kOnlineWorkerStack);
    const int rc = pthread_create(&handle_, &attr, entry, arg);
    (void)pthread_attr_destroy(&attr);
    joinable_ = (rc == 0);
    return joinable_;
}
#endif

void OnlineClient::start_worker(WorkerConfig cfg, bool preserve_room_state)
{
    reap_retired(false);
    {
        std::lock_guard<std::mutex> lock(rx_mutex_);
        rx_.clear();
    }
    auto session = std::make_shared<WorkerSession>();
    session->id = next_session_id_++;
    active_session_id_ = session->id;
    active_session_ = session;

    notice_.clear();
    last_answer_.clear();
    last_close_code_ = 0;
    was_replaced_ = false;
    clear_round_intents();
    if (!preserve_room_state)
    {
        state_ = ConnectionState::connecting;
        status_message_ = cfg.is_create ? "Creating room..." : "Joining room...";
        has_room_ = false;
        room_ = {};
        room_code_ = cfg.code;
        my_seat_ = 0;
        my_secret_.clear();
        live_n_ = 0;
        active_round_ = 0;
        clock_has_offset_ = false;
        clock_offset_ms_ = 0;
        reset_round_live();
    }

#if defined(__PS4__)
    struct StartArg
    {
        OnlineClient *self;
        std::shared_ptr<WorkerSession> session;
        WorkerConfig cfg;
    };
    auto *arg = new StartArg{this, session, std::move(cfg)};
    auto entry = [](void *raw) -> void *
    {
        std::unique_ptr<StartArg> p(static_cast<StartArg *>(raw));
        p->self->worker_main(std::move(p->session), std::move(p->cfg));
        return nullptr;
    };
    if (!active_thread_.start(entry, arg))
    {
        delete arg;
        session->done.store(true, std::memory_order_release);
        WorkerEvent ev;
        ev.kind = EventKind::closed_final;
        ev.message = "Couldn't start network thread.";
        ev.answer = "thread";
        push_event(session->id, std::move(ev));
    }
#else
    active_thread_ = std::thread(&OnlineClient::worker_main, this, session, std::move(cfg));
#endif
}

void OnlineClient::retire_active_worker(bool send_leave_first, bool wait_join)
{
    active_session_id_ = 0;
    if (active_session_)
    {
        if (send_leave_first)
            active_session_->send_leave.store(true, std::memory_order_relaxed);
        active_session_->stop.store(true, std::memory_order_relaxed);
    }
    if (active_thread_.joinable())
    {
        if (wait_join)
        {
            active_thread_.join();
        }
        else
        {
            retired_.push_back({active_session_, std::move(active_thread_)});
        }
    }
    active_session_.reset();
    {
        std::lock_guard<std::mutex> lock(rx_mutex_);
        rx_.clear();
    }
}

void OnlineClient::reap_retired(bool wait_all)
{
    auto it = retired_.begin();
    while (it != retired_.end())
    {
        if (wait_all || !it->session || it->session->done.load(std::memory_order_acquire))
        {
            if (it->thread.joinable())
                it->thread.join();
            it = retired_.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void OnlineClient::enqueue_decisive(std::string kind, int round, std::string payload)
{
    if (payload.empty() || !active_session_)
        return;
    std::lock_guard<std::mutex> lock(active_session_->tx_mutex);
    // Replace any unsent older command of the same kind for the same round.
    for (auto it = active_session_->tx_decisive.begin(); it != active_session_->tx_decisive.end();)
    {
        if (it->kind == kind && it->round == round)
            it = active_session_->tx_decisive.erase(it);
        else
            ++it;
    }
    if (active_session_->tx_decisive.size() >= kMaxTxQueue)
        active_session_->tx_decisive.pop_front();
    active_session_->tx_decisive.push_back(
        {std::move(kind), round, std::move(payload), steady_now_ms()});
}

void OnlineClient::enqueue_live(PendingLive draft)
{
    if (!active_session_)
        return;
    std::lock_guard<std::mutex> lock(active_session_->tx_mutex);
    // Always keep only the single newest live update so outages never build a backlog. The
    // worker writes it when it leaves, with the pitch since the last one that did.
    active_session_->pending_live = std::move(draft);
}

void OnlineClient::push_event(std::uint64_t session_id, WorkerEvent ev)
{
    ev.session_id = session_id;
    std::lock_guard<std::mutex> lock(rx_mutex_);
    if (rx_.size() >= kMaxRxQueue)
        rx_.pop_front();
    rx_.push_back(std::move(ev));
}

void OnlineClient::send_song(std::string_view fingerprint)
{
    enqueue_decisive("song", 0, encode_song(fingerprint));
}

void OnlineClient::send_have(int round, bool have)
{
    intent_have_ = std::make_pair(round, have);
    if (!have)
        intent_ready_.reset();
    enqueue_decisive("have", round, encode_have(round, have));
}

void OnlineClient::send_ready(int round, const std::vector<SingerChoice> &singers)
{
    intent_ready_ = std::make_pair(round, singers);
    enqueue_decisive("ready", round, encode_ready(round, singers));
}

void OnlineClient::send_start(int round)
{
    enqueue_decisive("start", round, encode_start(round));
}

void OnlineClient::send_cancel(int round)
{
    enqueue_decisive("cancel", round, encode_cancel(round));
}

void OnlineClient::send_live(int round, int pos_ms, LivePlaybackState state,
                             const std::vector<LiveSingerOut> &singers)
{
    if (round != active_round_)
    {
        active_round_ = round;
        live_n_ = 0;
    }
    // Two numbers each: the one below stays free for a message that catches up on pitch.
    live_n_ += 2;
    enqueue_live({round, live_n_, pos_ms, state, singers});
}

void OnlineClient::send_done(int round, const std::vector<std::pair<int, int>> &place_scores)
{
    intent_done_ = std::make_pair(round, place_scores);
    enqueue_decisive("done", round, encode_done(round, place_scores));
}

void OnlineClient::send_give_up(int round)
{
    intent_give_up_ = round;
    enqueue_decisive("give_up", round, encode_give_up(round));
}

void OnlineClient::trigger_clock_sync()
{
    if (active_session_)
        active_session_->want_clock_sync.store(true, std::memory_order_relaxed);
}

std::string OnlineClient::take_notice()
{
    std::string out = std::move(notice_);
    notice_.clear();
    return out;
}

std::string OnlineClient::reconnect_text(std::int64_t now_ms) const
{
    const std::string why = status_message_.empty() ? "Connection lost." : status_message_;
    const std::int64_t left_s = (retry_at_ms_ - now_ms + 999) / 1000;
    if (left_s <= 0)
        return why + " Trying again...";
    if (left_s > 120)
        return why + " Trying again in " + std::to_string((left_s + 59) / 60) + " min.";
    return why + " Trying again in " + std::to_string(left_s) + " s.";
}

std::int64_t OnlineClient::local_start_time_ms() const
{
    if (!has_room_ || !room_.round || !room_.round->at || !clock_has_offset_)
        return 0;
    return *room_.round->at - clock_offset_ms_;
}

void RemotePitch::clear()
{
    time_ = filled();
    newest_ = kEmpty;
}

void RemotePitch::add(int pos_ms, std::span<const std::optional<int>> pitch)
{
    const auto count = std::int64_t(pitch.size());
    for (std::int64_t i = 0; i < count; ++i)
    {
        const std::int64_t t = std::int64_t(pos_ms) - (count - 1 - i) * kStepMs;
        if (t <= std::int64_t(kEmpty) || t > INT32_MAX)
            continue;
        const auto at = index(floor_slot(t));
        // A slot that holds a later moment keeps it: this piece came too late for it.
        if (time_[at] != kEmpty && time_[at] > t)
            continue;
        time_[at] = std::int32_t(t);
        const auto &v = pitch[std::size_t(i)];
        tenths_[at] = v ? std::int16_t(std::clamp(*v, -2000, 2000)) : kNone;
        if (newest_ == kEmpty || t > newest_)
            newest_ = std::int32_t(t);
    }
}

void LineDelay::update(double dt, std::optional<double> lag_s)
{
    if (dt > 0)
        worst_ = std::max(0., worst_ - kForget * dt);
    if (lag_s)
    {
        worst_ = known_ ? std::max(worst_, *lag_s) : *lag_s;
        known_ = true;
    }
    if (!known_ || dt <= 0)
        return;
    const double target = std::clamp(worst_ + kMargin, kLeast, kMost);
    const double step = kSlew * dt;
    seconds_ += std::clamp(target - seconds_, -step, step);
}

std::vector<LivePitchSender::Message> LivePitchSender::plan(const Draft &draft) const
{
    std::vector<Message> out;
    const auto slot_of = [](std::int64_t ms) { return ms >= 0 ? ms / 50 : -((-ms + 49) / 50); };
    const std::int64_t end = slot_of(draft.pos_ms);
    const std::int64_t offset = std::int64_t(draft.pos_ms) - end * 50;
    std::size_t kept = 0;
    for (const auto &singer : draft.singers)
        kept = std::max(kept, std::min(singer.pitch.size(), kMostKept));
    std::int64_t first = round_ == draft.round && last_slot_ != INT64_MIN
                             ? last_slot_ + 1
                             : end - std::int64_t(kMostPerMessage) + 1;
    // What is no longer kept can't be sent: a gap after a long outage.
    first = std::max(first, end - std::int64_t(kept) + 1);
    const bool has_pitch = kept > 0 && first <= end;
    // The values of one singer from slot `from` to `to`, the last one of their list at `end`.
    const auto slice = [&](const LiveSingerOut &singer, std::int64_t from, std::int64_t to)
    {
        std::vector<std::optional<int>> values;
        for (auto n = from; n <= to; ++n)
        {
            const std::int64_t back = end - n;
            const std::int64_t size = std::int64_t(std::min(singer.pitch.size(), kMostKept));
            values.push_back(back < size ? singer.pitch[std::size_t(size - 1 - back)]
                                         : std::nullopt);
        }
        return values;
    };
    std::int64_t main_from = first;
    if (has_pitch && end - first + 1 > std::int64_t(kMostPerMessage))
    {
        main_from = end - std::int64_t(kMostPerMessage) + 1;
        const std::int64_t catch_end = main_from - 1;
        std::vector<LiveSingerOut> early;
        Message m;
        m.round = draft.round;
        m.has_pitch = true;
        m.last_slot = catch_end;
        for (const auto &singer : draft.singers)
        {
            LiveSingerOut e;
            e.place = singer.place;
            // The scores already sent: never lower than before, and not ahead of their time.
            if (round_ == draft.round)
                for (const auto &[place, score] : scores_)
                    if (place == singer.place)
                        e.score = score;
            e.pitch = slice(singer, first, catch_end);
            m.scores.emplace_back(e.place, e.score);
            early.push_back(std::move(e));
        }
        m.text =
            encode_live(draft.round, draft.n - 1, int(catch_end * 50 + offset), draft.state, early);
        if (!m.text.empty())
            out.push_back(std::move(m));
    }
    Message m;
    m.round = draft.round;
    m.has_pitch = has_pitch;
    m.last_slot = end;
    std::vector<LiveSingerOut> singers = draft.singers;
    for (auto &singer : singers)
    {
        singer.pitch =
            has_pitch ? slice(singer, main_from, end) : std::vector<std::optional<int>>{};
        m.scores.emplace_back(singer.place, singer.score);
    }
    m.text = encode_live(draft.round, draft.n, draft.pos_ms, draft.state, singers);
    if (!m.text.empty())
        out.push_back(std::move(m));
    return out;
}

void LivePitchSender::sent(const Message &message)
{
    if (message.round != round_)
    {
        round_ = message.round;
        last_slot_ = INT64_MIN;
    }
    if (message.has_pitch)
        last_slot_ = std::max(last_slot_, message.last_slot);
    scores_ = message.scores;
}

void OnlineClient::reset_round_live()
{
    remote_singers_.clear();
    for (auto &h : local_history_)
        h.clear();
}

void OnlineClient::record_local_score(int place, int pos_ms, int score)
{
    if (place < 1 || place > kMaxLocalSingers)
        return;
    local_history_[static_cast<std::size_t>(place - 1)].record(pos_ms, score);
}

bool OnlineClient::is_remote_grey(int seat, std::int64_t now_ms) const
{
    if (has_room_)
    {
        const RoomConsole *c = room_.find_console(seat);
        if (c == nullptr || !c->online)
            return true;
    }
    bool found = false;
    for (const RemoteSingerState &rs : remote_singers_)
    {
        if (rs.seat == seat)
        {
            found = true;
            if (!rs.has_live || now_ms - rs.last_heard_ms >= kRemoteGreyMs)
                return true;
        }
    }
    return !found;
}

std::vector<RankingEntry>
OnlineClient::build_ranking(std::int64_t now_ms, int local_pos_ms,
                            const std::array<int, kMaxLocalSingers> &local_scores,
                            const std::array<bool, kMaxLocalSingers> &local_active,
                            const std::array<std::string, kMaxLocalSingers> &local_names) const
{
    std::vector<RankingEntry> out;
    if (!has_room_ || !room_.round)
        return out;

    // Determine a common comparison position: if any remote singer has sent live data,
    // use the minimum recent remote pos_ms so we compare fairly at the same point of the song.
    int compare_pos = local_pos_ms;
    bool have_remote_pos = false;
    for (const RemoteSingerState &rs : remote_singers_)
    {
        if (rs.seat != my_seat_ && rs.has_live && now_ms - rs.last_heard_ms < kRemoteGreyMs)
        {
            if (!have_remote_pos || rs.pos_ms < compare_pos)
            {
                compare_pos = rs.pos_ms;
                have_remote_pos = true;
            }
        }
    }

    for (const RoundSinger &rs : room_.round->singers)
    {
        RankingEntry e;
        e.seat = rs.seat;
        e.place = rs.place;
        if (rs.seat == my_seat_)
        {
            const int idx = rs.place - 1;
            if (idx < 0 || idx >= kMaxLocalSingers || !local_active[static_cast<std::size_t>(idx)])
                continue;
            e.local_index = idx;
            e.name = local_names[static_cast<std::size_t>(idx)];
            e.score = have_remote_pos
                          ? local_history_[static_cast<std::size_t>(idx)].score_at(
                                compare_pos, local_scores[static_cast<std::size_t>(idx)])
                          : local_scores[static_cast<std::size_t>(idx)];
            e.compared_pos_ms = have_remote_pos ? compare_pos : local_pos_ms;
            e.grey = false;
        }
        else
        {
            e.local_index = -1;
            const RoomConsole *c = room_.find_console(rs.seat);
            e.name = "Singer " + std::to_string(rs.place);
            if (c != nullptr)
            {
                for (const SingerIdentity &sid : c->singers)
                {
                    if (sid.place == rs.place)
                    {
                        e.name = format_name(sid.name, rs.place);
                        break;
                    }
                }
            }
            const RemoteSingerState *found = nullptr;
            for (const RemoteSingerState &st : remote_singers_)
            {
                if (st.seat == rs.seat && st.place == rs.place)
                {
                    found = &st;
                    break;
                }
            }
            e.score = found ? found->score : 0;
            e.compared_pos_ms = found ? found->pos_ms : 0;
            e.grey = (c == nullptr || !c->online) || (found == nullptr) || !found->has_live ||
                     (now_ms - found->last_heard_ms >= kRemoteGreyMs);
        }
        out.push_back(std::move(e));
    }

    std::sort(out.begin(), out.end(),
              [](const RankingEntry &a, const RankingEntry &b)
              {
                  if (a.score != b.score)
                      return a.score > b.score;
                  if (a.seat != b.seat)
                      return a.seat < b.seat;
                  return a.place < b.place;
              });
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        if (i > 0 && out[i].score == out[i - 1].score)
            out[i].rank = out[i - 1].rank;
        else
            out[i].rank = static_cast<int>(i + 1);
    }
    return out;
}

std::optional<SavedRoom> OnlineClient::saved_room() const
{
    return data_.room;
}

void OnlineClient::poll()
{
    reap_retired(false);
    std::deque<WorkerEvent> batch;
    {
        std::lock_guard<std::mutex> lock(rx_mutex_);
        batch.swap(rx_);
    }

    for (WorkerEvent &ev : batch)
    {
        if (ev.session_id != active_session_id_)
            continue;
        switch (ev.kind)
        {
        case EventKind::connecting:
            state_ = ConnectionState::connecting;
            status_message_ = ev.message;
            break;
        case EventKind::welcome:
            state_ = ConnectionState::connected;
            returned_ = true;
            room_code_ = ev.welcome.code;
            my_seat_ = ev.welcome.seat;
            my_secret_ = ev.welcome.secret;
            // Singing went on while we were away, and the newest `live` of that time is still to be
            // sent. Counting on from the server's number would put the next ones below it, and
            // it would drop them all until they have caught up.
            live_n_ = std::max(live_n_, ev.welcome.n);
            status_message_.clear();
            data_.room = SavedRoom{room_code_, my_seat_, my_secret_};
            if (!data_root_.empty())
                (void)save_online_data(data_root_, data_);
            break;
        case EventKind::room:
        {
            const int prev_round = (has_room_ && room_.round) ? room_.round->round : 0;
            const RoomPhase prev_phase = has_room_ ? room_.phase : RoomPhase::choosing;
            room_ = std::move(ev.room);
            has_room_ = true;
            const int cur_round = room_.round ? room_.round->round : 0;
            if (active_session_)
            {
                std::lock_guard<std::mutex> lock(active_session_->tx_mutex);
                active_session_->current_round = cur_round;
                // Drop any queued commands from an older round so they never overtake a newer one.
                for (auto it = active_session_->tx_decisive.begin();
                     it != active_session_->tx_decisive.end();)
                {
                    if (it->round > 0 && it->round < cur_round)
                        it = active_session_->tx_decisive.erase(it);
                    else
                        ++it;
                }
                if (active_session_->pending_live &&
                    active_session_->pending_live->round < cur_round)
                    active_session_->pending_live.reset();
            }
            if (cur_round != prev_round)
            {
                active_round_ = cur_round;
                if (cur_round != 0 && prev_round != 0)
                    live_n_ = 0;
                clear_round_intents();
                reset_round_live();
            }
            if (room_.phase == RoomPhase::preparing &&
                (prev_phase != RoomPhase::preparing || cur_round != prev_round))
            {
                if (active_session_)
                    active_session_->want_clock_sync.store(true, std::memory_order_relaxed);
            }
            // Re-send decisive messages if the server's room snapshot shows they did not arrive
            // (e.g. dropped during a reconnect/outage).
            if (const RoomConsole *me = my_console(); me != nullptr && room_.round)
            {
                if (room_.phase == RoomPhase::singing)
                {
                    if (me->state == ConsoleState::done)
                        intent_done_.reset();
                    else if (me->state == ConsoleState::gave_up)
                        intent_give_up_.reset();
                    else if (me->state == ConsoleState::singing)
                    {
                        if (intent_done_ && intent_done_->first == cur_round)
                            enqueue_decisive("done", cur_round,
                                             encode_done(cur_round, intent_done_->second));
                        else if (intent_give_up_ && *intent_give_up_ == cur_round)
                            enqueue_decisive("give_up", cur_round, encode_give_up(cur_round));
                    }
                }
                else if (room_.phase == RoomPhase::preparing && me->state != ConsoleState::idle)
                {
                    // A change of the choice can get lost as well. Only after a return, or every
                    // answer to an older `ready` would look like that.
                    const bool is_lost = me->state != ConsoleState::ready ||
                                         (returned_ && intent_ready_ &&
                                          !has_choices(room_, my_seat_, intent_ready_->second));
                    if (me->state == ConsoleState::ready && intent_ready_ &&
                        has_choices(room_, my_seat_, intent_ready_->second))
                        intent_ready_.reset();
                    if (me->state != ConsoleState::asked)
                        intent_have_.reset();
                    if (intent_ready_ && intent_ready_->first == cur_round && is_lost)
                    {
                        enqueue_decisive("ready", cur_round,
                                         encode_ready(cur_round, intent_ready_->second));
                    }
                    else if (intent_have_ && intent_have_->first == cur_round &&
                             me->state == ConsoleState::asked)
                    {
                        enqueue_decisive("have", cur_round,
                                         encode_have(cur_round, intent_have_->second));
                    }
                }
            }
            else if (room_.phase == RoomPhase::choosing)
            {
                clear_round_intents();
            }
            returned_ = false;
            break;
        }
        case EventKind::live:
            for (const LiveSingerIn &s : ev.live.singers)
            {
                RemoteSingerState *slot = nullptr;
                for (RemoteSingerState &existing : remote_singers_)
                {
                    if (existing.seat == ev.live.seat && existing.place == s.place)
                    {
                        slot = &existing;
                        break;
                    }
                }
                if (slot == nullptr)
                {
                    remote_singers_.push_back({});
                    slot = &remote_singers_.back();
                }
                slot->seat = ev.live.seat;
                slot->place = s.place;
                slot->score = s.score;
                slot->pos_ms = ev.live.pos;
                slot->playback = ev.live.state;
                slot->last_heard_ms = ev.event_now_ms;
                slot->has_live = true;
                slot->pitch.add(ev.live.pos, s.pitch);
            }
            break;
        case EventKind::clock_offset:
            clock_has_offset_ = true;
            clock_offset_ms_ = ev.clock_offset_ms;
            break;
        case EventKind::non_final_error:
            notice_ = describe_non_final_error(ev.error);
            if (ev.error.code == "singers" || ev.error.code == "not_ready" ||
                ev.error.code == "phase")
            {
                intent_ready_.reset();
                ++ready_rejected_revision_;
            }
            break;
        case EventKind::reconnecting:
            state_ = ConnectionState::reconnecting;
            status_message_ = ev.message;
            last_answer_ = std::move(ev.answer);
            retry_at_ms_ = ev.retry_at_ms;
            break;
        case EventKind::closed_final:
            state_ = ConnectionState::failed;
            status_message_ = ev.message;
            last_answer_ = std::move(ev.answer);
            last_close_code_ = ev.close_code;
            was_replaced_ = ev.replaced;
            clear_round_intents();
            if (ev.clear_saved)
            {
                data_.room.reset();
                if (!data_root_.empty())
                    (void)save_online_data(data_root_, data_);
            }
            break;
        }
    }
}

void OnlineClient::worker_main(std::shared_ptr<WorkerSession> session, WorkerConfig cfg)
{
    struct DoneGuard
    {
        std::shared_ptr<WorkerSession> s;
        ~DoneGuard()
        {
            if (s)
                s->done.store(true, std::memory_order_release);
        }
    } done_guard{session};

    const std::uint64_t sid = session->id;
    std::string active_code = cfg.code;
    std::optional<BackSeat> active_back = cfg.back;
    bool create_first = cfg.is_create;
    // From then on this console belongs into a room and goes on trying to be there. Before, it is
    // told why it can't come in, and the player decides.
    bool was_in_room = cfg.back.has_value();
    ReturnPlan plan(seed_name_rng() ^ reinterpret_cast<std::uintptr_t>(session.get()));
    // Kept over returns: the pitch goes on where the last message that left ended.
    LivePitchSender pitch_out;

    std::string answer;
    const auto give_up = [&](const ErrorGuidance &g, int close_code)
    {
        WorkerEvent ev;
        ev.answer = answer;
        ev.kind = EventKind::closed_final;
        ev.message = g.message + (g.used_up ? " Try again after midnight UTC." : "");
        ev.close_code = close_code;
        ev.replaced = (close_code == 4009);
        ev.clear_saved = g.clear_saved_room;
        push_event(sid, std::move(ev));
    };
    // Says why and waits before the next try; false: that was all, and the player knows.
    const auto wait_to_return = [&](ErrorGuidance g, int close_code)
    {
        const std::int64_t now_ms = return_timer_.now_ms();
        plan.lost(now_ms);
        if (g.used_up)
            plan.only_kept_shortly(now_ms);
        if (g.retry_without_back && active_back)
        {
            active_back.reset();
            plan.seat_gone(now_ms);
            g.message += " Joining anew.";
            g.should_reconnect = true;
        }
        if (!g.should_reconnect)
        {
            give_up(g, close_code);
            return false;
        }
        const auto wait_ms = plan.next_wait_ms(now_ms, g.retry_after_s);
        if (!wait_ms)
        {
            if (g.retry_after_s <= 60)
                g.message = "The way back took too long. Your place in the room is gone.";
            give_up(g, close_code);
            return false;
        }
        WorkerEvent ev;
        ev.kind = EventKind::reconnecting;
        ev.message = g.message;
        ev.answer = answer;
        ev.retry_at_ms = steady_now_ms() + *wait_ms;
        push_event(sid, std::move(ev));
        return_timer_.wait(*wait_ms, session->stop);
        return !session->stop.load(std::memory_order_relaxed);
    };

    while (!session->stop.load(std::memory_order_relaxed))
    {
        auto ws = factory_();
        if (!ws)
        {
            WorkerEvent ev;
            ev.kind = EventKind::closed_final;
            ev.message = "Online transport unavailable.";
            push_event(sid, std::move(ev));
            return;
        }

        const bool use_create = create_first && active_code.empty();
        const std::string url = cfg.ws_base + (use_create ? "/v1/create" : "/v1/join");
        std::vector<std::pair<std::string, std::string>> headers;
        if (!use_create)
            headers.emplace_back("X-Room-Key", active_code);

        const WsOpenResult open = ws->connect(url, headers, session->stop);
        if (session->stop.load(std::memory_order_relaxed))
        {
            ws->close();
            return;
        }

        if (!open.ok)
        {
            answer = http_answer(open);
            if (!wait_to_return(describe_http_failure(open.http_status, open.room_error,
                                                      open.retry_after_s, open.transport_err,
                                                      was_in_room),
                                0))
                return;
            continue;
        }

        // Send hello immediately.
        const std::string hello =
            encode_hello(cfg.game_version, cfg.scoring_version, cfg.singers, active_back);
        if (hello.empty() || !ws->send_text(hello, session->stop))
        {
            ws->close();
            answer = "hello not sent";
            if (!wait_to_return(describe_close_code(0, std::nullopt, 0, was_in_room), 0))
                return;
            continue;
        }

        bool welcomed = false;
        const std::int64_t connected_ms = steady_now_ms();
        std::int64_t last_rx_ms = connected_ms;
        std::int64_t last_ping_ms = connected_ms;
        // Outbound rate limiter: stay comfortably below the server's 30 burst / 5 per second.
        double rate_tokens = 20.0;
        std::int64_t rate_last_ms = connected_ms;
        ClockSync clock;
        std::optional<ErrorMsg> last_server_error;
        bool need_reconnect = false;
        bool no_answer = false;
        int close_code = 0;

        while (!session->stop.load(std::memory_order_relaxed))
        {
            const std::int64_t now_ms = steady_now_ms();
            if (now_ms > rate_last_ms)
            {
                rate_tokens = std::min(20.0, rate_tokens + double(now_ms - rate_last_ms) * 0.0045);
                rate_last_ms = now_ms;
            }

            // Check hello timeout (10 s).
            if (!welcomed && now_ms - connected_ms >= kHelloTimeoutMs)
            {
                no_answer = true;
                need_reconnect = true;
                break;
            }

            // Check dead connection timeout (45 s with nothing received at all).
            if (welcomed && now_ms - last_rx_ms >= kDeadConnectionMs)
            {
                no_answer = true;
                need_reconnect = true;
                break;
            }

            // Send 20 s ping.
            if (welcomed && now_ms - last_ping_ms >= kPingIntervalMs)
            {
                if (!ws->send_text(encode_ping(), session->stop))
                {
                    need_reconnect = true;
                    break;
                }
                last_ping_ms = now_ms;
            }

            // Trigger clock sync if requested by frame thread.
            if (welcomed && session->want_clock_sync.exchange(false, std::memory_order_relaxed))
                clock.begin(now_ms, true);

            // Drive sequential clock sync.
            if (welcomed && rate_tokens >= 1.0)
            {
                if (const auto c = clock.poll_send(now_ms))
                {
                    rate_tokens -= 1.0;
                    if (!ws->send_text(encode_clock(*c), session->stop))
                    {
                        need_reconnect = true;
                        break;
                    }
                }
            }

            // Drain outbound queue: decisive commands first (never dropped), then at most one
            // coalesced latest `live` update, always respecting the rate limiter.
            if (welcomed)
            {
                while (rate_tokens >= 1.0)
                {
                    std::optional<DecisiveCmd> cmd;
                    std::optional<PendingLive> live_msg;
                    {
                        std::lock_guard<std::mutex> lock(session->tx_mutex);
                        while (!session->tx_decisive.empty() &&
                               session->tx_decisive.front().round > 0 &&
                               session->tx_decisive.front().round < session->current_round)
                        {
                            session->tx_decisive.pop_front();
                        }
                        // PROTOCOL.md sets the clock before `ready`: the song may start with the
                        // answer to it, and the moment of its start is worked out only then.
                        if (!session->tx_decisive.empty() &&
                            session->tx_decisive.front().kind == "ready" &&
                            (session->want_clock_sync.load(std::memory_order_relaxed) ||
                             !clock.done()) &&
                            now_ms - session->tx_decisive.front().since_ms < kReadyWaitsMs)
                            break;
                        if (!session->tx_decisive.empty())
                        {
                            cmd = std::move(session->tx_decisive.front());
                            session->tx_decisive.pop_front();
                        }
                        else if (session->pending_live)
                        {
                            if (session->pending_live->round >= session->current_round)
                                live_msg = std::move(session->pending_live);
                            session->pending_live.reset();
                        }
                    }
                    if (!cmd && !live_msg)
                        break;
                    if (cmd)
                    {
                        rate_tokens -= 1.0;
                        if (!ws->send_text(cmd->payload, session->stop))
                        {
                            // Put decisive command back at front so it is never lost on reconnect.
                            std::lock_guard<std::mutex> lock(session->tx_mutex);
                            session->tx_decisive.push_front(std::move(*cmd));
                            need_reconnect = true;
                            break;
                        }
                        continue;
                    }
                    // Pitch that didn't leave stays with `pitch_out` for the next message.
                    for (const auto &message : pitch_out.plan(*live_msg))
                    {
                        rate_tokens -= 1.0;
                        if (!ws->send_text(message.text, session->stop))
                        {
                            need_reconnect = true;
                            break;
                        }
                        pitch_out.sent(message);
                    }
                    if (need_reconnect)
                        break;
                }
                if (need_reconnect)
                    break;
            }

            // Poll for incoming messages (25 ms slice keeps shutdown fast).
            WsEvent wev = ws->poll(25, session->stop);
            if (session->stop.load(std::memory_order_relaxed))
                break;

            if (wev.kind == WsPollKind::none)
                continue;

            if (wev.kind == WsPollKind::closed || wev.kind == WsPollKind::error)
            {
                close_code = wev.close_code;
                need_reconnect = true;
                break;
            }

            // Message received.
            const std::int64_t rx_now = steady_now_ms();
            last_rx_ms = rx_now;
            auto parsed = parse_server_message(wev.text);
            if (!parsed)
                continue;

            switch (parsed->kind)
            {
            case ServerMsgKind::ignored:
            case ServerMsgKind::pong:
                break;
            case ServerMsgKind::welcome:
                welcomed = true;
                was_in_room = true;
                plan.connected(return_timer_.now_ms());
                create_first = false;
                active_code = parsed->welcome.code;
                active_back = BackSeat{parsed->welcome.seat, parsed->welcome.secret};
                clock.begin(rx_now, false);
                {
                    WorkerEvent ev;
                    ev.kind = EventKind::welcome;
                    ev.welcome = std::move(parsed->welcome);
                    push_event(sid, std::move(ev));
                }
                break;
            case ServerMsgKind::room:
            {
                if (active_back)
                {
                    plan.heard_room(parsed->room, active_back->seat,
                                    clock.has_offset() ? std::optional(clock.offset_ms())
                                                       : std::nullopt,
                                    return_timer_.now_ms());
                    if (const RoomConsole *me = parsed->room.find_console(active_back->seat))
                        cfg.known_singers = me->singers;
                }
                WorkerEvent ev;
                ev.kind = EventKind::room;
                ev.room = std::move(parsed->room);
                push_event(sid, std::move(ev));
                break;
            }
            case ServerMsgKind::live:
            {
                WorkerEvent ev;
                ev.kind = EventKind::live;
                ev.live = std::move(parsed->live);
                ev.event_now_ms = rx_now;
                push_event(sid, std::move(ev));
                break;
            }
            case ServerMsgKind::clock:
                clock.on_reply(parsed->clock.c, parsed->clock.s, rx_now);
                if (clock.has_offset())
                {
                    WorkerEvent ev;
                    ev.kind = EventKind::clock_offset;
                    ev.clock_offset_ms = clock.offset_ms();
                    push_event(sid, std::move(ev));
                }
                break;
            case ServerMsgKind::error:
                if (parsed->error.is_final)
                {
                    // PROTOCOL.md: close our own side right away on final error.
                    last_server_error = parsed->error;
                    close_code = final_close_code(parsed->error.code);
                    need_reconnect = true;
                }
                else
                {
                    WorkerEvent ev;
                    ev.kind = EventKind::non_final_error;
                    ev.error = std::move(parsed->error);
                    push_event(sid, std::move(ev));
                }
                break;
            }
            if (need_reconnect)
                break;
        }

        // Graceful leave if requested.
        if (session->stop.load(std::memory_order_relaxed))
        {
            if (session->send_leave.load(std::memory_order_relaxed) && welcomed)
            {
                std::atomic<bool> no_abort{false};
                (void)ws->send_text(encode_leave(), no_abort);
                // Briefly wait up to 250 ms for server close 4014 (off the frame thread!).
                const std::int64_t end = steady_now_ms() + 250;
                while (steady_now_ms() < end)
                {
                    const WsEvent wev = ws->poll(25, no_abort);
                    if (wev.kind == WsPollKind::closed || wev.kind == WsPollKind::error)
                        break;
                }
            }
            ws->close();
            return;
        }

        ws->close();

        // Once the seat is gone, only a way in is left: then the room can really be full.
        const bool has_seat = was_in_room && (active_back || (close_code != 4007));
        ErrorGuidance g =
            describe_close_code(close_code, last_server_error, cfg.scoring_version, has_seat);
        answer = "close " + std::to_string(close_code);
        if (no_answer)
        {
            answer = "silence";
            g.message = "The server doesn't answer.";
        }
        if (g.used_up && last_server_error && last_server_error->until_ms && clock.has_offset())
        {
            const std::int64_t left_ms =
                *last_server_error->until_ms - clock.server_time_for_local(steady_now_ms());
            g.retry_after_s =
                static_cast<int>(std::clamp<std::int64_t>(left_ms / 1000 + 1, 1, 86400));
        }
        if (g.without_new_singers)
        {
            // What the room has for this seat always fits, and so does a single one.
            if (!cfg.known_singers.empty() && cfg.known_singers != cfg.singers)
                cfg.singers = cfg.known_singers;
            else if (cfg.singers.size() > 1)
                cfg.singers.resize(1);
            else
                g.should_reconnect = false;
            WorkerEvent ev;
            ev.kind = EventKind::non_final_error;
            ev.error.code = "full";
            push_event(sid, std::move(ev));
        }
        if (!wait_to_return(std::move(g), close_code))
            return;
    }
}

} // namespace hui::online
