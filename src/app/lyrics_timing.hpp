// GoldenNote - The lyrics timing in words, its test's clock, and the log's line on timing.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "audio/mixer.hpp"
#include "karaoke/timing_fit.hpp"
#include "yt/log.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace hui::app
{

inline std::string lyrics_timing_words(int ms)
{
    return std::to_string(std::abs(ms)) + (ms < 0 ? " ms earlier" : ms > 0 ? " ms later" : " ms");
}

// Where the test's steady click is, in clicks: 3.0 when the fourth leaves the game. The same
// moment that a song's position stands for, so that what fits here fits there.
class PulseClock
{
  public:
    static constexpr double kPeriodUs = 1e6 * audio::Mixer::kPulseFrames / audio::kSampleRate;

    void reset()
    {
        known_ = false;
    }
    void heard(std::int64_t us)
    {
        const double at = static_cast<double>(us);
        if (!known_)
        {
            first_ = at;
            known_ = true;
            return;
        }
        // The sound card takes its samples in pieces; the mark shall not twitch with them.
        const double wrong = std::remainder(at - first_, kPeriodUs);
        first_ += std::abs(wrong) > 50000 ? wrong : wrong * .2;
    }
    bool known() const
    {
        return known_;
    }
    double position(std::int64_t us) const
    {
        return (static_cast<double>(us) - first_) / kPeriodUs;
    }

  private:
    double first_ = 0;
    bool known_ = false;
};

// Works out, in small pieces while the results show, how each singer's singing fitted in time.
class TimingReports
{
  public:
    void add(int singer, const ::karaoke::PreparedSong &song,
             std::vector<::karaoke::SungMoment> sung)
    {
        waiting_.push_back({singer, ::karaoke::TimingFit(song, std::move(sung))});
    }
    bool empty() const
    {
        return waiting_.empty();
    }
    // Once a frame. A song of five minutes takes some three seconds per singer.
    void update()
    {
        constexpr std::size_t kPiece = 10000;
        if (waiting_.empty() || !waiting_.front().fit.step(kPiece))
            return;
        report(waiting_.front());
        waiting_.erase(waiting_.begin());
    }

  private:
    struct Waiting
    {
        int singer;
        ::karaoke::TimingFit fit;
    };
    static void report(const Waiting &w)
    {
        const auto r = w.fit.result();
        if (!r.enough)
        {
            yt::log::line("sing timing singer=%d not enough singing to tell, moments=%zu", w.singer,
                          r.moments);
            return;
        }
        const auto percent = [](double share)
        { return static_cast<int>(std::lround(share * 100)); };
        std::string all;
        for (int i = 0; i < ::karaoke::TimingFit::kShifts; ++i)
            all += (i ? "," : "") + std::to_string(percent(w.fit.share(i)));
        yt::log::line(
            "sing timing singer=%d best_ms=%+d (%+d..%+d) best=%d%% at_0=%d%% moments=%zu "
            "from_-300_to_300=%s",
            w.singer, r.best_ms, r.from_ms, r.to_ms, percent(r.best), percent(r.unshifted),
            r.moments, all.c_str());
    }
    std::vector<Waiting> waiting_;
};

} // namespace hui::app
