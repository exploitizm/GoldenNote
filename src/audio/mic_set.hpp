// GoldenNote - Several local microphones: which are chosen, which device each one is (T-032).
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Only a computer has this. Nothing here opens a device: the shell does (pc/audio.hpp), and only
// those a slot names. All of it runs on the frame thread.
//
// Privacy: a device's name can hold a person's name. It is for the screen and the player's own
// settings, never for the log or the network.

#pragma once

#include "audio/mic_source.hpp"
#include "core/settings.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hui::audio
{

// A recording device the system knows about, opened or not.
struct MicDevice
{
    std::uint32_t id = 0; // the system's number while it is plugged in; never 0
    std::string name;
    int channels = 1;
    bool standard = false; // the one the system would choose
    int twin = 0;          // filled in by MicTable

    bool operator==(const MicDevice &) const = default;
};

// One local input: a chosen microphone, or the system's standard one.
struct MicSlot
{
    bool used = false;
    bool chosen = false;      // by the player; otherwise it follows the system's standard
    MicChoice mic;            // while following, only the name, and empty if there is none
    std::uint32_t device = 0; // 0: not plugged in
    std::string name, suffix; // for the screen: shorten the name, keep the suffix
    MicSource *source = nullptr;
};

class MicSet
{
  public:
    virtual ~MicSet() = default;
    // Goes up whenever slots or devices change.
    virtual unsigned revision() const = 0;
    virtual const MicSlot &slot(std::size_t index) const = 0;
    virtual std::span<const MicDevice> devices() const = 0;
    // The system lets no program use microphones.
    virtual bool refused() const = 0;
};

// "Microphone (USB Audio Device)", as Windows names them, says most in the brackets.
inline std::string short_mic_name(const std::string &name)
{
    const auto open = name.find(" (");
    if (open == std::string::npos || name.back() != ')' || name.size() - open <= 4)
        return name;
    return name.substr(open + 2, name.size() - open - 3);
}

// SingStar's dongle has a microphone on each channel. Its USB product name is "USBMIC"; the
// wireless receiver's is a guess. A wrong guess only changes what stands first in the list.
inline bool two_mics_likely(const MicDevice &device)
{
    std::string low = device.name;
    for (char &c : low)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return device.channels == 2 &&
           (low.find("usbmic") != std::string::npos || low.find("singstar") != std::string::npos);
}

// What is saved and compared: cut between two characters if it is too long.
inline std::string mic_key(std::string name)
{
    if (name.size() > MicChoice::kLongestName)
    {
        std::size_t end = MicChoice::kLongestName;
        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80)
            --end;
        name.resize(end);
    }
    return name;
}

class MicTable final : public MicSet
{
  public:
    static constexpr std::size_t kSlots = MicChoice::kSlots;

    // Until the first look at the devices it follows a standard one that isn't there.
    MicTable()
    {
        update({}, {});
    }
    void set_source(std::size_t slot, MicSource *source)
    {
        slots_[slot].source = source;
        ++revision_;
    }
    void set_refused(bool refused)
    {
        refused_ = refused;
    }
    // Brings the slots in line with what is chosen and what is plugged in.
    void update(const std::vector<MicChoice> &choices, std::vector<MicDevice> devices)
    {
        for (auto &device : devices)
            device.name = mic_key(std::move(device.name));
        number(choices, devices);
        std::array<MicSlot, kSlots> next;
        for (std::size_t i = 0; i < kSlots; ++i)
            next[i].source = slots_[i].source;
        bool any = false;
        for (const auto &choice : choices)
        {
            if (choice.slot < 0 || choice.slot >= MicChoice::kSlots)
                continue;
            any = true;
            auto &slot = next[static_cast<std::size_t>(choice.slot)];
            slot.used = slot.chosen = true;
            slot.mic = choice;
            for (const auto &device : devices)
                if (device.name == choice.name && device.twin == choice.twin)
                    slot.device = device.id;
        }
        if (!any)
        {
            next[0].used = true;
            for (const auto &device : devices)
                if (device.standard && next[0].device == 0)
                {
                    next[0].device = device.id;
                    next[0].mic.name = device.name;
                    next[0].mic.twin = device.twin;
                }
        }
        label(next);
        bool same = devices == devices_;
        for (std::size_t i = 0; i < kSlots; ++i)
            same = same && next[i].used == slots_[i].used && next[i].chosen == slots_[i].chosen &&
                   next[i].mic == slots_[i].mic && next[i].device == slots_[i].device;
        if (same)
            return;
        slots_ = std::move(next);
        devices_ = std::move(devices);
        ++revision_;
    }

    unsigned revision() const override
    {
        return revision_;
    }
    const MicSlot &slot(std::size_t index) const override
    {
        return slots_[index];
    }
    std::span<const MicDevice> devices() const override
    {
        return devices_;
    }
    bool refused() const override
    {
        return refused_;
    }

  private:
    // The system tells two devices of one name apart only while they are plugged in. So a device
    // keeps its number until it goes, and a new one gets the number of a chosen one that is
    // missing, or else the lowest free one, in the system's order.
    void number(const std::vector<MicChoice> &choices, std::vector<MicDevice> &devices) const
    {
        std::vector<bool> fresh(devices.size(), true);
        for (std::size_t i = 0; i < devices.size(); ++i)
            for (const auto &known : devices_)
                if (known.id == devices[i].id && known.name == devices[i].name)
                {
                    devices[i].twin = known.twin;
                    fresh[i] = false;
                }
        const auto taken = [&](const std::string &name, int twin, std::size_t before)
        {
            for (std::size_t i = 0; i < devices.size(); ++i)
                if (devices[i].name == name && devices[i].twin == twin && (!fresh[i] || i < before))
                    return true;
            return false;
        };
        for (std::size_t i = 0; i < devices.size(); ++i)
            if (fresh[i])
            {
                int twin = 0;
                while (taken(devices[i].name, twin, i))
                    ++twin;
                devices[i].twin = twin;
            }
        const auto chosen = [&](const std::string &name, int twin)
        {
            return std::any_of(choices.begin(), choices.end(), [&](const MicChoice &c)
                               { return c.slot >= 0 && c.name == name && c.twin == twin; });
        };
        for (const auto &choice : choices)
        {
            if (choice.slot < 0 || taken(choice.name, choice.twin, devices.size()))
                continue;
            for (std::size_t i = 0; i < devices.size(); ++i)
                if (fresh[i] && devices[i].name == choice.name &&
                    !chosen(choice.name, devices[i].twin))
                {
                    devices[i].twin = choice.twin;
                    break;
                }
        }
    }
    static void label(std::array<MicSlot, kSlots> &slots)
    {
        for (auto &slot : slots)
        {
            if (!slot.used)
                continue;
            if (!slot.chosen)
            {
                slot.name = "Microphone";
                continue;
            }
            slot.name = short_mic_name(slot.mic.name);
            for (const auto &other : slots)
                if (other.used && other.mic.name != slot.mic.name &&
                    short_mic_name(other.mic.name) == slot.name)
                {
                    slot.name = slot.mic.name; // "Line In (X)" beside "Microphone (X)"
                    break;
                }
            if (slot.mic.twin > 0)
                slot.suffix = " " + std::to_string(slot.mic.twin + 1);
            if (slot.mic.channel != MicChoice::Channel::both)
                slot.suffix += slot.mic.channel == MicChoice::Channel::left ? " left" : " right";
        }
    }

    std::array<MicSlot, kSlots> slots_{};
    std::vector<MicDevice> devices_;
    unsigned revision_ = 0;
    bool refused_ = false;
};

// How the player uses a device.
enum class MicUse : std::uint8_t
{
    off,
    one,
    two // left and right
};

inline bool mics_chosen(const Settings &settings)
{
    return std::any_of(settings.mics.begin(), settings.mics.end(),
                       [](const MicChoice &mic) { return mic.slot >= 0; });
}
inline int mics_used(const Settings &settings)
{
    return static_cast<int>(std::count_if(settings.mics.begin(), settings.mics.end(),
                                          [](const MicChoice &mic) { return mic.slot >= 0; }));
}
inline MicUse mic_use(const Settings &settings, const MicDevice &device)
{
    for (const auto &mic : settings.mics)
        if (mic.slot >= 0 && mic.name == device.name && mic.twin == device.twin)
            return mic.channel == MicChoice::Channel::both ? MicUse::one : MicUse::two;
    return MicUse::off;
}

namespace detail
{
// Takes the lowest free slot. A delay that was measured on this device before is kept.
inline void add_mic(Settings &settings, const MicDevice &device, MicChoice::Channel channel,
                    int delay_ms)
{
    int slot = 0;
    for (bool free = false; !free; slot += free ? 0 : 1)
        free = std::none_of(settings.mics.begin(), settings.mics.end(),
                            [&](const MicChoice &mic) { return mic.slot == slot; });
    MicChoice *known = nullptr;
    for (auto &mic : settings.mics)
        if (mic.name == device.name && mic.twin == device.twin)
        {
            if (mic.channel == channel)
                known = &mic;
            else if (delay_ms < 0)
                delay_ms = mic.delay_ms; // the same wire and the same driver
        }
    if (known != nullptr)
    {
        known->slot = slot;
        if (known->delay_ms < 0)
            known->delay_ms = delay_ms;
        return;
    }
    if (settings.mics.size() >= MicChoice::kMost)
        settings.mics.erase(std::find_if(settings.mics.begin(), settings.mics.end(),
                                         [](const MicChoice &mic) { return mic.slot < 0; }));
    settings.mics.push_back({device.name, device.twin, channel, slot, delay_ms});
}
} // namespace detail

// Uses a device this way, or takes it away if it is used so already. The first choice also keeps
// the standard microphone that was there until then. False: that would be more than four.
inline bool choose_mic(Settings &settings, std::span<const MicDevice> devices,
                       const MicDevice &device, MicUse use)
{
    const MicUse now = mic_use(settings, device);
    const bool following = !mics_chosen(settings);
    const MicDevice *standard = nullptr;
    for (const auto &other : devices)
        if (following && other.standard && standard == nullptr)
            standard = &other;
    const bool keep = standard != nullptr && standard->id != device.id;
    const int others = mics_used(settings) - static_cast<int>(now) + (keep ? 1 : 0);
    if (now != use && others + static_cast<int>(use) > MicChoice::kSlots)
        return false;
    const int delay = settings.measured ? settings.round_trip_ms : -1;
    if (keep)
        detail::add_mic(settings, *standard, MicChoice::Channel::both, delay);
    for (auto &mic : settings.mics)
        if (mic.name == device.name && mic.twin == device.twin)
            mic.slot = -1;
    if (now == use || use == MicUse::off)
        return true;
    const int own = standard != nullptr && !keep ? delay : -1;
    if (use == MicUse::one)
        detail::add_mic(settings, device, MicChoice::Channel::both, own);
    else
        for (auto channel : {MicChoice::Channel::left, MicChoice::Channel::right})
            detail::add_mic(settings, device, channel, own);
    return true;
}

} // namespace hui::audio
