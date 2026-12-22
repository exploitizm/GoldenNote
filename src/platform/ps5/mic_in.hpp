// GoldenNote - The controller's microphone through sceAudioIn, on its own thread.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The only place that calls sceAudioIn*. Facts about the library: it only works
// in a title started from the home screen (a payload process has no audio
// service); the port is opened early and kept, because a late open can fail
// under memory load. The game uses type 1 (general), 48 kHz, S16 mono and
// 256-frame grains, measured on firmware 12.70. Privacy: the samples go from
// the port into the ring and nowhere else; the log gets result codes, states
// and counts.

#pragma once

#include "audio/mic_source.hpp"

#include <atomic>
#include <cstdint>

namespace hui::ps5
{

// Opened once, early, and kept for the whole run. Nothing here can stop or
// delay the game: a port that will not open, or stops delivering, is tried
// again every 10 s by the capture thread.
//
// The object must outlive the process's last frame (give it static storage):
// stop() gives up on a thread that hangs in the console's library.
class MicIn final : public audio::MicSource
{
  public:
    MicIn() = default;
    MicIn(const MicIn &) = delete;
    MicIn &operator=(const MicIn &) = delete;

    // Main thread, once, before the renderer takes its memory: a late open can
    // fail for lack of it. Starts the user service (Pad::open() accepts that),
    // makes the first attempt to open the port and starts the capture thread.
    void start();

    // Main thread: ends the capture and lets the thread close the port. Takes
    // at most about 200 ms; a port whose thread hangs is left open. Call it
    // after Pad::close(), as it may end the user service.
    void stop();

    // audio::MicSource, on the frame thread. These also write the log lines
    // about what the capture thread met while streaming, where it may not log.
    bool read(audio::MicGrain &out) override;
    std::int64_t now_us() const override;

  private:
    static void *thread_main(void *self);
    void run();
    void open_port();
    void close_port();
    void stream();
    // Sleeps in short steps; false once stop() was called.
    bool wait_us(std::int64_t microseconds) const;
    void log_silent(std::int32_t silent);
    void log_read_error();

    // ---- the thread that has the port (main until the thread runs) ----
    int user_ = -1;
    bool initialized_ = false;
    int handle_ = -1;
    int failed_call_ = 0; // which call of open_port() failed last, and how
    int failed_code_ = 0;
    std::uint32_t attempts_ = 0;
    std::uint64_t serial_ = 0;
    std::int32_t silent_ = 0; // the last valid silent state

    // ---- main thread ----
    bool owns_user_service_ = false;
    bool running_ = false;
    std::int32_t logged_silent_ = -1;
    std::uint32_t seen_silent_ = 0; // bit n: the value n was logged before
    std::int64_t silent_log_us_ = 0;
    std::int32_t logged_error_ = 0;

    // ---- between them ----
    audio::MicRing ring_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> left_{false};        // the thread touches the port no more
    std::atomic<bool> close_taken_{false}; // the last close: the thread's, or given up
    std::atomic<std::int32_t> read_error_{0};
    std::atomic<std::uint64_t> grains_{0};
    std::atomic<std::uint64_t> errors_{0};
    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<std::uint32_t> paced_{0};
};

} // namespace hui::ps5
