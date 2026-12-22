// GoldenNote - SDL playback and up to four microphones.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "capture.hpp"
#include "shell.hpp"
#include "audio/bleed_gate.hpp"
#include "audio/mic_set.hpp"
#include "audio/mixer.hpp"
#include "platform/ps5/system.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace hui::pc
{
// Microphones: audio::MicTable says which are chosen and which device each one is. Only those are
// opened; asking the system for its list opens nothing. Their names never go into the log.
class Sound final : public audio::MicSource
{
  public:
    explicit Sound(audio::Mixer &mixer) : mixer_(mixer)
    {
        for (std::size_t i = 0; i < inputs_.size(); ++i)
            table_.set_source(i, &inputs_[i]);
    }
    ~Sound()
    {
        for (auto &port : ports_)
            SDL_DestroyAudioStream(port.stream);
        SDL_DestroyAudioStream(out_);
    }
    audio::LevelRing levels;
    std::int64_t now_us() const override
    {
        return sys::monotonic_us();
    }
    // Each microphone is read through its own source in set().
    bool read(audio::MicGrain &) override
    {
        return false;
    }
    audio::MicSet *set() override
    {
        return &table_;
    }

    bool start()
    {
        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, audio::kSampleRate};
        out_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, play, this);
        if (!out_ || !SDL_ResumeAudioStreamDevice(out_))
            return false;
        describe(out_, "output");
        return true;
    }

    // Once per frame. `changed`: a recording device came or went. Device events are delivered on
    // the frame thread too.
    void update(bool changed, const std::vector<MicChoice> &mics)
    {
        const auto now = now_us();
        if (changed || now >= look_ || mics != mics_)
        {
            look_ = now + kLookUs;
            mics_ = mics;
            table_.update(mics_, devices());
            table_.set_refused(microphones_refused());
        }
        const auto wanted = wants();
        for (auto &port : ports_)
        {
            if (!port.stream)
                continue;
            const bool keep = std::find(wanted.begin(), wanted.end(), port.want) != wanted.end();
            // The standard one is opened anew whenever something is plugged in or out: it may be
            // another device now. The others go on undisturbed.
            if (port.failed || !keep || (changed && port.want.device == kStandard))
            {
                // One the player took away opens at once when it is chosen again.
                if (!keep)
                    attempts_[port.want.first()] = {};
                close(port);
            }
        }
        for (std::size_t i = 0; i < wanted.size(); ++i)
        {
            const auto &want = wanted[i];
            if (want.device == 0 || std::any_of(ports_.begin(), ports_.end(), [&](const Port &port)
                                                { return port.stream && port.want == want; }))
                continue;
            auto &attempt = attempts_[want.first()];
            if (attempt.want == want && now < attempt.next && !changed)
                continue;
            if (attempt.want != want || changed)
                attempt = {want, 0, kRetryUs, false};
            if (open(want, attempt.logged))
            {
                attempt.logged = false;
                attempt.wait = kRetryUs;
                attempt.next = now + kRetryUs; // if it fails again at once
            }
            else
            {
                // Opening can take a while, and others may be singing.
                attempt.logged = true;
                attempt.next = now + attempt.wait;
                attempt.wait = std::min(attempt.wait * 2, kLongestRetryUs);
            }
        }
    }

  private:
    static constexpr std::uint32_t kStandard = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    static constexpr std::int64_t kLookUs = 2000000, kRetryUs = 2000000, kLongestRetryUs = 32000000;
    static constexpr int kMics = int(audio::MicTable::kSlots);

    struct Input final : Capture
    {
        std::int64_t now_us() const override
        {
            return sys::monotonic_us();
        }
    };
    // A device to open, and whose microphones are on it: one, or the left and the right one.
    struct Want
    {
        std::uint32_t device = 0;
        int one = -1, left = -1, right = -1;
        bool operator==(const Want &) const = default;
        std::size_t first() const
        {
            return std::size_t(one >= 0 ? one : left >= 0 ? left : right);
        }
        bool stereo() const
        {
            return one < 0;
        }
    };
    struct Port
    {
        Sound *sound = nullptr;
        Want want;
        SDL_AudioStream *stream = nullptr;
        std::atomic<bool> failed{false};
    };
    struct Attempt
    {
        Want want;
        std::int64_t next = 0, wait = kRetryUs;
        bool logged = false;
    };

    // What the system knows. This opens no device.
    static std::vector<audio::MicDevice> devices()
    {
        std::vector<audio::MicDevice> list;
        int count = 0;
        SDL_AudioDeviceID *ids = SDL_GetAudioRecordingDevices(&count);
        const char *standard = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_RECORDING);
        const std::string first = standard ? standard : "";
        bool found = false;
        for (int i = 0; ids && i < count; ++i)
        {
            const char *name = SDL_GetAudioDeviceName(ids[i]);
            if (!name) // gone in this very moment
                continue;
            audio::MicDevice device;
            device.id = ids[i];
            device.name = name;
            SDL_AudioSpec spec{};
            if (SDL_GetAudioDeviceFormat(ids[i], &spec, nullptr))
                device.channels = spec.channels;
            device.standard = !found && device.name == first;
            found |= device.standard;
            list.push_back(std::move(device));
        }
        SDL_free(ids);
        return list;
    }
    std::vector<Want> wants() const
    {
        std::vector<Want> list;
        for (int i = 0; i < kMics; ++i)
        {
            const auto &slot = table_.slot(std::size_t(i));
            if (!slot.used)
                continue;
            if (!slot.chosen)
                list.push_back({kStandard, i});
            else if (slot.mic.channel == MicChoice::Channel::both)
                list.push_back({slot.device, i});
            else
            {
                auto at = std::find_if(list.begin(), list.end(), [&](const Want &w)
                                       { return w.stereo() && w.device == slot.device; });
                if (slot.device == 0 || at == list.end())
                    at = list.insert(list.end(), {slot.device});
                (slot.mic.channel == MicChoice::Channel::left ? at->left : at->right) = i;
            }
        }
        return list;
    }
    void close(Port &port)
    {
        // Lets the callback finish, so that from here on this thread may write to the inputs.
        SDL_DestroyAudioStream(port.stream);
        port.stream = nullptr;
        for (int i : {port.want.one, port.want.left, port.want.right})
            if (i >= 0)
                inputs_[std::size_t(i)].gap();
    }
    bool open(const Want &want, bool quiet)
    {
        const std::string label = "microphone " + std::to_string(want.first() + 1);
        for (auto &port : ports_)
        {
            if (port.stream)
                continue;
            port.sound = this;
            port.want = want;
            port.failed = false;
            SDL_AudioSpec spec{SDL_AUDIO_S16, want.stereo() ? 2 : 1, audio::kMicSampleRate};
            port.stream = SDL_OpenAudioDeviceStream(want.device, &spec, record, &port);
            if (port.stream && SDL_ResumeAudioStreamDevice(port.stream))
            {
                describe(port.stream, label.c_str());
                return true;
            }
            std::string why = SDL_GetError();
            SDL_DestroyAudioStream(port.stream);
            port.stream = nullptr;
            for (const auto &device : table_.devices())
                if (why.find(device.name) != std::string::npos)
                    why = "the system's message names the device";
            if (!quiet)
                sys::log("%s unavailable: %s", label.c_str(), why.c_str());
            return false;
        }
        return false;
    }

    static void describe(SDL_AudioStream *stream, const char *label)
    {
        SDL_AudioSpec spec{};
        int frames = 0;
        if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &spec, &frames))
            sys::log("%s: %d frames at %d Hz", label, frames, spec.freq);
    }

    static void SDLCALL play(void *user, SDL_AudioStream *stream, int needed, int)
    {
        auto &self = *static_cast<Sound *>(user);
        alignas(64) std::int16_t block[256 * 2];
        for (; needed > 0; needed -= int(sizeof block))
        {
            self.mixer_.render(block, 256);
            auto stamp = sys::monotonic_us();
            if (!SDL_PutAudioStreamData(stream, block, sizeof block))
            {
                self.window_.reset();
                return;
            }
            self.mixer_.submitted(stamp);
            if (!self.levels.push_with(
                    [&](audio::OutputLevel &level)
                    { level = audio::output_level(self.window_, stamp, block); }))
                self.window_.reset();
        }
    }
    // On the device's own thread. It touches only this port's inputs.
    static void SDLCALL record(void *user, SDL_AudioStream *stream, int, int)
    {
        auto &port = *static_cast<Port *>(user);
        auto &inputs = port.sound->inputs_;
        const auto end = sys::monotonic_us();
        const int channels = port.want.stereo() ? 2 : 1;
        std::int16_t buffer[2048];
        int bytes = SDL_GetAudioStreamAvailable(stream);
        while (bytes > 0)
        {
            int received =
                SDL_GetAudioStreamData(stream, buffer, std::min(bytes, int(sizeof buffer)));
            if (received <= 0)
            {
                bytes = received;
                break;
            }
            bytes -= received;
            const auto last = end - (bytes / 2 / channels) * 1000000LL / audio::kMicSampleRate;
            const std::span samples(buffer, size_t(received) / sizeof(buffer[0]));
            if (channels == 1)
                inputs[std::size_t(port.want.one)].receive(samples, last);
            else
                receive_pair(samples, last,
                             port.want.left < 0 ? nullptr : &inputs[std::size_t(port.want.left)],
                             port.want.right < 0 ? nullptr : &inputs[std::size_t(port.want.right)]);
        }
        if (bytes < 0)
            port.failed = true;
    }

    audio::SpectrumWindow window_;
    audio::Mixer &mixer_;
    SDL_AudioStream *out_ = nullptr;
    audio::MicTable table_;
    std::vector<MicChoice> mics_;
    std::int64_t look_ = 0;
    using Inputs = std::array<Input, audio::MicTable::kSlots>;
    // On the heap: four rings are more than 1 MB, and Windows gives a program a small stack.
    std::unique_ptr<Inputs> made_ = std::make_unique<Inputs>();
    Inputs &inputs_ = *made_;
    std::array<Port, audio::MicTable::kSlots> ports_;
    std::array<Attempt, audio::MicTable::kSlots> attempts_;
};
} // namespace hui::pc
