// GoldenNote - Local karaoke parties and singer profiles.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <memory>
#include <string>
#include <functional>
#include <atomic>
#include <mutex>
#include <deque>
namespace hui::net
{
// One in-flight request per HTTP connection. The server never waits for the frame thread.
struct PartyCall
{
    std::string input, output;
    std::function<std::string()> search;
    std::atomic<bool> ready{false};
};
class Companion
{
    std::mutex mutex;
    std::deque<std::shared_ptr<PartyCall>> pending;

  public:
    std::shared_ptr<PartyCall> submit(std::string_view body)
    {
        std::lock_guard lock(mutex);
        if (pending.size() >= 32)
            return {};
        auto job = std::make_shared<PartyCall>();
        job->input = body;
        pending.push_back(job);
        return job;
    }
    std::shared_ptr<PartyCall> take()
    {
        std::lock_guard lock(mutex);
        if (pending.empty())
            return {};
        auto job = pending.front();
        pending.pop_front();
        return job;
    }
};
} // namespace hui::net
