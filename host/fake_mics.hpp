// GoldenNote - A computer with made-up microphones: plugged in and out, mono and stereo, each with
// its own clock and block size, through the same table and grain code as the real ones (T-032).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once
#include "../pc/capture.hpp"
#include "audio/mic_set.hpp"

#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace hui::host
{
class FakeMics final : public audio::MicSource
{
  public:
    // What a channel hears at a moment, -1 to 1.
    using Sound = std::function<double(int channel, double seconds)>;
    struct Device
    {
        audio::MicDevice info;
        bool plugged = true;
        Sound sound;
        int block = 480;  // frames per callback
        double ppm = 0;   // how much its clock runs fast
        double taken = 0; // seconds of sound handed over
        bool opened = false, ever_opened = false;
    };
    static constexpr double kStart = 10; // the clock doesn't begin at nothing

    FakeMics()
    {
        for (std::size_t i = 0; i < inputs_.size(); ++i)
        {
            inputs_[i].clock = this;
            table.set_source(i, &inputs_[i]);
        }
    }
    Device &add(std::string name, int channels, Sound sound = {})
    {
        auto device = std::make_unique<Device>();
        device->info.id = ++last_id_;
        device->info.name = std::move(name);
        device->info.channels = channels;
        device->info.standard = devices.empty();
        device->sound = std::move(sound);
        devices.push_back(std::move(device));
        return *devices.back();
    }
    // Back in, the system knows it by another number.
    void plug(Device &device, bool in)
    {
        if (in && !device.plugged)
            device.info.id = ++last_id_;
        device.plugged = in;
    }
    // What the shell does once per frame.
    void update(const std::vector<MicChoice> &choices)
    {
        std::vector<audio::MicDevice> list;
        for (const auto &device : devices)
            if (device->plugged)
                list.push_back(device->info);
        table.update(choices, list);
        for (const auto &device : devices)
        {
            bool wanted = false;
            for (std::size_t i = 0; i < audio::MicTable::kSlots; ++i)
                wanted |= device->plugged && table.slot(i).used &&
                          table.slot(i).device == device->info.id;
            if (device->opened && !wanted)
                for (std::size_t i = 0; i < from_.size(); ++i)
                    if (from_[i] == device.get())
                        inputs_[i].gap();
            if (wanted && !device->opened)
                device->taken = seconds_;
            device->opened = wanted;
            device->ever_opened |= wanted;
        }
        for (std::size_t i = 0; i < from_.size(); ++i)
        {
            from_[i] = nullptr;
            for (const auto &device : devices)
                if (device->opened && table.slot(i).used && table.slot(i).device == device->info.id)
                    from_[i] = device.get();
        }
    }
    // Time passes. Every device calls back when a block of its own is full, in the order of the
    // list, or backwards.
    void advance(double seconds, bool backwards = false)
    {
        seconds_ += seconds;
        for (std::size_t n = 0; n < devices.size(); ++n)
        {
            auto &device = *devices[backwards ? devices.size() - 1 - n : n];
            if (!device.opened)
                continue;
            const double rate = audio::kMicSampleRate * (1 + device.ppm * 1e-6);
            while (device.taken + device.block / rate <= seconds_)
            {
                record(device, rate);
                device.taken += device.block / rate;
            }
        }
    }
    double seconds() const
    {
        return seconds_;
    }
    std::int64_t now_us() const override
    {
        return std::llround((kStart + seconds_) * 1e6);
    }
    bool read(audio::MicGrain &) override
    {
        return false;
    }
    audio::MicSet *set() override
    {
        return &table;
    }

    audio::MicTable table;
    std::vector<std::unique_ptr<Device>> devices;

  private:
    struct Input final : pc::Capture
    {
        const FakeMics *clock = nullptr;
        std::int64_t now_us() const override
        {
            return clock->now_us();
        }
    };
    void record(Device &device, double rate)
    {
        const int channels = device.info.channels == 2 ? 2 : 1;
        block_.resize(std::size_t(device.block * channels));
        for (int i = 0; i < device.block; ++i)
            for (int c = 0; c < channels; ++c)
            {
                const double v = device.sound ? device.sound(c, device.taken + (i + 1) / rate) : 0;
                block_[std::size_t(i * channels + c)] =
                    static_cast<std::int16_t>(std::lround(std::clamp(v, -1., 1.) * 32767));
            }
        const std::int64_t end = std::llround((kStart + device.taken + device.block / rate) * 1e6);
        pc::Capture *one = nullptr, *left = nullptr, *right = nullptr;
        for (std::size_t i = 0; i < from_.size(); ++i)
            if (from_[i] == &device)
            {
                using Channel = MicChoice::Channel;
                const auto channel = table.slot(i).mic.channel;
                (channel == Channel::both   ? one
                 : channel == Channel::left ? left
                                            : right) = &inputs_[i];
            }
        if (left || right)
            pc::receive_pair(block_, end, left, right);
        if (!one)
            return;
        if (channels == 2)
        {
            for (int i = 0; i < device.block; ++i)
                block_[std::size_t(i)] = static_cast<std::int16_t>(
                    (block_[std::size_t(2 * i)] + block_[std::size_t(2 * i + 1)]) / 2);
            block_.resize(std::size_t(device.block));
        }
        one->receive(block_, end);
    }

    double seconds_ = 0;
    std::uint32_t last_id_ = 100;
    using Inputs = std::array<Input, audio::MicTable::kSlots>;
    // On the heap: four rings are more than 1 MB, and Windows gives a program a small stack.
    std::unique_ptr<Inputs> made_ = std::make_unique<Inputs>();
    Inputs &inputs_ = *made_;
    std::array<Device *, audio::MicTable::kSlots> from_{};
    std::vector<std::int16_t> block_;
};
} // namespace hui::host
