// GoldenNote - The controller's microphone through sceAudioIn, on its own thread.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "platform/ps5/mic_in.hpp"

#include "platform/ps5/system.hpp"
#include "yt/log.hpp"

#include <algorithm>
#include <cstddef>
#include <pthread.h>

extern "C"
{
    int sceUserServiceInitialize(const void *params);
    int sceUserServiceTerminate(void);
    int sceUserServiceGetInitialUser(int *user);
    int sceAudioInInit(void);
    int sceAudioInOpen(int user, std::uint32_t type, std::uint32_t index, std::uint32_t frames,
                       std::uint32_t frequency, std::uint32_t parameter);
    int sceAudioInInput(int handle, void *samples);
    int sceAudioInGetSilentState(int handle);
    int sceAudioInClose(int handle);
}

namespace hui::ps5
{
namespace
{

constexpr int kUserServiceRunning = static_cast<int>(0x80960003);
// sceAudioInInit: "already started", by whichever name.
constexpr int kAudioInRunning1 = static_cast<int>(0x8026000e);
constexpr int kAudioInRunning2 = static_cast<int>(0x8026000c);

// The set-up T-001 proved with the DualSense mic (D-024).
constexpr std::uint32_t kTypeGeneral = 1;
constexpr std::uint32_t kParameterS16Mono = 0;

constexpr std::int64_t kRetryUs = 10000000;
constexpr std::int64_t kGiveUpUs = 1000000; // of failed reads, then the port is reopened
constexpr std::uint32_t kErrorSleepUs = 5000;

// sceAudioInInput was reported to stop blocking on other consoles. After this
// many instant returns in a row the thread paces itself until a call blocks
// again: a little under a grain's 5333 us, so a real backlog still drains.
constexpr std::int64_t kInstantUs = 500;
constexpr std::uint32_t kInstantRun = 32;
constexpr std::uint32_t kPaceUs = 5000;

constexpr std::int64_t kLeaveUs = 100000; // how long stop() waits, per step

unsigned hex(int code)
{
    return static_cast<unsigned>(code);
}

} // namespace

void MicIn::start()
{
    const int service = sceUserServiceInitialize(nullptr);
    owns_user_service_ = service == 0;
    yt::log::line("mic: sceUserServiceInitialize=0x%08x%s", hex(service),
                  service == kUserServiceRunning ? " (already started)" : "");
    open_port();

    pthread_t thread{};
    // Never name threads: pthread_setname_np hangs on this platform.
    const int created = pthread_create(&thread, nullptr, &MicIn::thread_main, this);
    if (created != 0)
    {
        yt::log::line("mic: no capture thread (%d)", created);
        close_port();
        return;
    }
    // Never joined: stop() must be able to leave a hanging thread behind.
    pthread_detach(thread);
    running_ = true;
}

void MicIn::open_port()
{
    // Every result is logged; a retry that fails as the one before stays
    // quiet, or the retries would fill the log.
    ++attempts_;
    const auto failed = [this](int call, const char *name, int code)
    {
        if (call != failed_call_ || code != failed_code_)
            yt::log::line("mic: %s=0x%08x, trying again every 10 s", name, hex(code));
        failed_call_ = call;
        failed_code_ = code;
    };
    if (user_ < 0)
    {
        int user = -1;
        const int result = sceUserServiceGetInitialUser(&user);
        if (result != 0 || user < 0)
        {
            failed(1, "sceUserServiceGetInitialUser", result);
            return;
        }
        user_ = user;
        yt::log::line("mic: sceUserServiceGetInitialUser=0x%08x", hex(result));
    }
    if (!initialized_)
    {
        const int result = sceAudioInInit();
        const bool running = result == kAudioInRunning1 || result == kAudioInRunning2;
        if (result < 0 && !running)
        {
            failed(2, "sceAudioInInit", result);
            return;
        }
        initialized_ = true;
        yt::log::line("mic: sceAudioInInit=0x%08x%s", hex(result),
                      running ? " (already started)" : "");
    }
    const int handle = sceAudioInOpen(user_, kTypeGeneral, 0, audio::kMicGrainFrames,
                                      audio::kMicSampleRate, kParameterS16Mono);
    if (handle < 0)
    {
        failed(3, "sceAudioInOpen", handle);
        return;
    }
    handle_ = handle;
    yt::log::line("mic: sceAudioInOpen=0x%08x after %u tries", hex(handle), attempts_);
    attempts_ = 0;
    failed_call_ = 0;
    failed_code_ = 0;
}

void MicIn::close_port()
{
    if (handle_ < 0)
        return;
    const int result = sceAudioInClose(handle_);
    yt::log::line("mic: sceAudioInClose=0x%08x", hex(result));
    handle_ = -1;
}

void *MicIn::thread_main(void *self)
{
    static_cast<MicIn *>(self)->run();
    return nullptr;
}

void MicIn::run()
{
    while (!stop_.load(std::memory_order_acquire))
    {
        if (handle_ < 0)
        {
            if (!wait_us(kRetryUs))
                break;
            open_port();
            continue;
        }
        stream();
        if (stop_.load(std::memory_order_acquire))
            break;
        yt::log::line("mic: reads keep failing (0x%08x), closing the port",
                      hex(read_error_.load(std::memory_order_relaxed)));
        close_port();
    }
    // Unless stop() gave up waiting a moment ago.
    if (!close_taken_.exchange(true))
        close_port();
    left_.store(true, std::memory_order_release);
}

bool MicIn::wait_us(std::int64_t microseconds) const
{
    const std::int64_t end = sys::monotonic_us() + microseconds;
    while (sys::monotonic_us() < end)
    {
        if (stop_.load(std::memory_order_acquire))
            return false;
        sys::sleep_us(20000);
    }
    return !stop_.load(std::memory_order_acquire);
}

// Reads the port until stop(), or until a second of reads has failed. No
// allocation, no lock and no logging in here.
void MicIn::stream()
{
    // Far more than a grain, in case the port writes more than it was asked for.
    alignas(64) std::int16_t buffer[8192];
    std::int64_t failing_since = 0;
    std::uint32_t instant = 0;
    bool pacing = false;
    ++serial_; // what came before this port is not continuous with it
    while (!stop_.load(std::memory_order_acquire))
    {
        const std::int64_t before = sys::monotonic_us();
        const int result = sceAudioInInput(handle_, buffer);
        const std::int64_t after = sys::monotonic_us();
        ++serial_; // also for a grain that is lost: the reader sees the gap
        if (result <= 0)
        {
            read_error_.store(result, std::memory_order_relaxed);
            errors_.fetch_add(1, std::memory_order_relaxed);
            if (failing_since == 0)
                failing_since = after;
            else if (after - failing_since >= kGiveUpUs)
                return;
            sys::sleep_us(kErrorSleepUs);
            continue;
        }
        failing_since = 0;
        const int silent = sceAudioInGetSilentState(handle_);
        if (silent >= 0) // an error code is not a set of flags
            silent_ = silent;
        const std::uint32_t frames =
            std::min(static_cast<std::uint32_t>(result), audio::kMicGrainFrames);
        const bool fitted = ring_.push_with(
            [&](audio::MicGrain &grain)
            {
                grain.arrived_us = after;
                grain.serial = serial_;
                grain.silent = silent_;
                grain.frames = frames;
                grain.channels = 1;
                std::copy_n(buffer, frames, grain.samples.begin());
            });
        (fitted ? grains_ : dropped_).fetch_add(1, std::memory_order_relaxed);

        if (after - before >= kInstantUs)
        {
            instant = 0;
            pacing = false;
        }
        else if (++instant >= kInstantRun && !pacing)
        {
            pacing = true;
            paced_.fetch_add(1, std::memory_order_relaxed);
        }
        if (pacing)
            sys::sleep_us(kPaceUs);
    }
}

void MicIn::stop()
{
    if (!running_)
        return;
    running_ = false;
    stop_.store(true, std::memory_order_release);
    const auto left = [this]
    {
        const std::int64_t end = sys::monotonic_us() + kLeaveUs;
        while (!left_.load(std::memory_order_acquire))
        {
            if (sys::monotonic_us() > end)
                return false;
            sys::sleep_us(1000);
        }
        return true;
    };
    // The thread closes the port itself, so a close that hangs cannot hang the
    // game. A thread still inside a read after the wait finds the close taken;
    // one that is closing right now gets the time again.
    bool clean = left();
    if (!clean && close_taken_.exchange(true))
        clean = left();
    yt::log::line("mic: stopped %s grains=%llu errors=%llu dropped=%llu paced=%u",
                  clean ? "cleanly" : "with the port left open",
                  static_cast<unsigned long long>(grains_.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(errors_.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(dropped_.load(std::memory_order_relaxed)),
                  paced_.load(std::memory_order_relaxed));
    if (clean && owns_user_service_)
        sceUserServiceTerminate();
    owns_user_service_ = false;
}

bool MicIn::read(audio::MicGrain &out)
{
    if (ring_.pop(out))
    {
        log_silent(out.silent);
        return true;
    }
    log_read_error();
    return false;
}

std::int64_t MicIn::now_us() const
{
    return sys::monotonic_us();
}

void MicIn::log_silent(std::int32_t silent)
{
    if (silent == logged_silent_)
        return;
    // A value never seen before is logged at once; known ones at most once a
    // second, in case the state flickers.
    const std::uint32_t bit = silent < 32 ? 1u << silent : 0u;
    const std::int64_t now = sys::monotonic_us();
    if ((bit == 0 || (seen_silent_ & bit) != 0) && now - silent_log_us_ < 1000000)
        return;
    yt::log::line("mic: silent state %d -> %d", logged_silent_, silent);
    seen_silent_ |= bit;
    logged_silent_ = silent;
    silent_log_us_ = now;
}

void MicIn::log_read_error()
{
    const std::int32_t error = read_error_.load(std::memory_order_relaxed);
    if (error == logged_error_)
        return;
    logged_error_ = error;
    yt::log::line("mic: sceAudioInInput=0x%08x errors=%llu", hex(error),
                  static_cast<unsigned long long>(errors_.load(std::memory_order_relaxed)));
}

} // namespace hui::ps5
