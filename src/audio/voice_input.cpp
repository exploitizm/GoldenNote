// GoldenNote - What the singers' microphones say: state, level and timed pitch frames.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/voice_input.hpp"

#include <algorithm>
#include <cmath>

namespace hui::audio
{
namespace
{

constexpr std::int32_t kSilentNoMic = 1;
constexpr float kLevelFloorDb = -45.0f;
constexpr float kLevelTopDb = -6.0f;
// A 5 ms grain is shorter than one period of a low voice, so its power is
// smoothed over a few grains before it becomes a level.
constexpr float kPowerSeconds = 0.02f;
constexpr float kRiseSeconds = 0.02f;
constexpr float kFallSeconds = 0.3f;
// No grain for this long: nothing is there, whatever the last one said.
constexpr std::int64_t kQuietUs = 500000;

float approach(float value, float target, float dt, float seconds)
{
    return value + (target - value) * (1.0f - std::exp(-dt / seconds));
}

} // namespace

VoiceState voice_state(std::int32_t silent)
{
    if ((silent & kSilentNoMic) != 0)
        return VoiceState::none;
    return silent != 0 ? VoiceState::muted : VoiceState::connected;
}

float voice_level(float dbfs)
{
    return std::clamp((dbfs - kLevelFloorDb) / (kLevelTopDb - kLevelFloorDb), 0.0f, 1.0f);
}

VoiceInput::VoiceInput()
{
    locals_[0] = std::make_unique<Local>();
    locals_[0]->present = true;
    places_.sources.fill(none);
    places_.sources[0] = controller;
    phones_.state = net::ServerState::stopped;
    static_assert(::karaoke::PitchConfig{}.sample_rate == kMicSampleRate);
    static_assert(::karaoke::PitchConfig{}.hop * 2 >= kMicGrainFrames);
}

void VoiceInput::set_source(MicSource *source)
{
    source_ = source;
    set_ = source != nullptr ? source->set() : nullptr;
    if (set_ == nullptr)
    {
        // A console's one microphone, whatever there was before.
        for (std::size_t i = 1; i < kLocals; ++i)
            if (const int src = local(i); present(src))
            {
                leave(src);
                locals_[i]->reset(nullptr);
                locals_[i]->present = false;
            }
        Local &only = *locals_[0];
        only.reset(source);
        only.named = false;
        only.saved = -1;
        only.mic = {};
        if (!only.present)
        {
            only.present = true;
            place(controller);
        }
        return;
    }
    set_revision_ = set_->revision() - 1;
    sync_mics();
}

void VoiceInput::set_listening(bool on)
{
    if (on == listening_)
        return;
    listening_ = on;
    for (auto &p : inputs_)
        p.count = 0;
    for (auto &local : locals_)
        if (local)
        {
            local->frame_count = 0;
            local->detector.reset();
            local->window.reset();
            // The mapping runs on, so it is settled already.
            local->pitch_start = local->clock.samples();
        }
}

void VoiceInput::poll()
{
    poll_phones();
    sync_mics();
    for (std::size_t slot = 0; slot < kLocals; ++slot)
        if (locals_[slot])
            poll_local(slot);
}

void VoiceInput::poll_local(std::size_t slot)
{
    Local &local = *locals_[slot];
    local.frame_count = 0;
    if (local.source == nullptr)
        return;
    std::size_t taken = 0;
    while (taken < kMicRingGrains && local.source->read(grain_))
    {
        ++taken;
        if (!local.take(grain_, mono_))
            continue;
        const std::span<const float> mono(mono_.data(), std::min(grain_.frames, kMicGrainFrames));
        if (listener_)
            listener_->samples(VoiceInput::local(slot), mono,
                               std::llround(local.clock.time_us(
                                   static_cast<double>(local.clock.samples() - mono.size()))),
                               local.state);
        if (listening_)
            local.analyse(mono.data(), mono.size());
    }
    // Measured from poll to poll, not from the grains' stamps: after a frame
    // longer than the ring the newest grain is old although the mic is fine.
    const std::int64_t now = local.source->now_us();
    if (taken > 0)
        local.last_heard_us = now;
    else if (now - local.last_heard_us > kQuietUs)
        local.state = VoiceState::none;
    if (local.state != VoiceState::connected)
    {
        local.power = 0.0f;
        local.level = 0.0f;
    }
}

std::size_t VoiceInput::local_count() const
{
    return static_cast<std::size_t>(std::count_if(locals_.begin(), locals_.end(),
                                                  [](const auto &l) { return l && l->present; }));
}

std::uint64_t VoiceInput::restarts() const
{
    std::uint64_t sum = 0;
    for (const auto &local : locals_)
        sum += local ? local->restarts : 0;
    return sum;
}

// Takes over what the player chose. While somebody sings nothing moves: a microphone that is
// plugged out then only falls silent.
void VoiceInput::sync_mics()
{
    if (set_ == nullptr || held_ || set_revision_ == set_->revision())
        return;
    set_revision_ = set_->revision();
    bool moved = false;
    std::array<bool, kLocals> fresh{};
    for (std::size_t i = 0; i < kLocals; ++i)
    {
        const MicSlot &slot = set_->slot(i);
        const int src = local(i);
        if (!slot.used)
        {
            if (!present(src))
                continue;
            leave(src);
            locals_[i]->reset(nullptr);
            locals_[i]->present = false;
            ++locals_[i]->generation;
            moved = true;
            continue;
        }
        if (!locals_[i])
            locals_[i] = std::make_unique<Local>();
        Local &mic = *locals_[i];
        const bool same = mic.mic.name == slot.mic.name && mic.mic.twin == slot.mic.twin &&
                          mic.mic.channel == slot.mic.channel;
        // The standard microphone that the player then chooses by name, or the other way round,
        // stays who it was.
        const bool stays = mic.present && (same || !mic.named || !slot.chosen);
        if (!stays)
        {
            leave(src);
            ++mic.generation;
            mic.offered = false;
            fresh[i] = moved = true;
        }
        if (!mic.present || !same || mic.source != slot.source)
            mic.reset(slot.source);
        // Nothing the one before has recorded counts for this one.
        for (std::size_t n = 0; !stays && mic.source && n < kMicRingGrains; ++n)
            if (!mic.source->read(grain_))
                break;
        mic.present = true;
        mic.named = slot.chosen;
        mic.saved = slot.chosen ? slot.mic.delay_ms : -1;
        mic.mic = slot.mic;
    }
    if (!moved)
        return;
    settle();
    ++changes_;
    for (std::size_t i = 0; i < kLocals; ++i)
        if (fresh[i])
            place(local(i));
    // Who is left alone doesn't sing as Singer 2, unless somebody wanted that.
    if (local_count() == 1 && std::none_of(std::begin(phones_.phones), std::end(phones_.phones),
                                           [](const auto &p) { return p.used; }))
        for (std::size_t i = 0; i < kLocals; ++i)
            if (present(local(i)) && !chosen(local(i)))
            {
                leave(local(i));
                place(local(i));
            }
    place_phones();
}

void VoiceInput::Local::reset(MicSource *from)
{
    source = from;
    heard = false;
    state = VoiceState::none;
    frame_count = 0;
    power = 0.0f;
    level = 0.0f;
    restart();
}

void VoiceInput::Local::restart()
{
    clock.reset();
    detector.reset();
    window.reset();
    pitch_start = 0;
}

bool VoiceInput::Local::take(const MicGrain &grain, std::span<float> mono)
{
    const std::uint32_t count = std::min(grain.frames, kMicGrainFrames);
    if (count == 0 || grain.channels == 0 || grain.channels > kMicMaxChannels)
        return false;
    const bool lost = heard && grain.serial != last_serial + 1;
    heard = true;
    last_serial = grain.serial;
    if (lost)
    {
        ++restarts;
        restart();
    }
    if (!clock.add(grain.arrived_us, count))
    {
        ++restarts;
        restart();
        (void)clock.add(grain.arrived_us, count); // a first grain always fits
    }
    state = voice_state(grain.silent);

    for (std::uint32_t i = 0; i < count; ++i)
        mono[i] = static_cast<float>(grain.samples[static_cast<std::size_t>(i) * grain.channels]) /
                  32768.0f;
    measure(mono.data(), count);
    return true;
}

void VoiceInput::Local::measure(const float *mono, std::size_t count)
{
    float sum = 0.0f;
    for (std::size_t i = 0; i < count; ++i)
        sum += mono[i] * mono[i];
    const float dt = static_cast<float>(count) / static_cast<float>(kMicSampleRate);
    power = approach(power, sum / static_cast<float>(count), dt, kPowerSeconds);
    const float target = voice_level(10.0f * std::log10(std::max(power, 1e-12f)));
    level = approach(level, target, dt, target > level ? kRiseSeconds : kFallSeconds);
}

void VoiceInput::Local::analyse(const float *mono, std::size_t count)
{
    size_t consumed = 0;
    detector.push(mono, count);
    // Emptied after every grain: the detector's queue holds only 1.28 s, less
    // than a long frame stall leaves in the ring.
    ::karaoke::PitchFrame pitch;
    while (frame_count < frames.size() && detector.pop(pitch))
    {
        const double position = static_cast<double>(pitch_start) + pitch.t_s * kMicSampleRate;
        // A grain can end between hops or produce two pitches. Advance the
        // profile only to the sample that produced this particular pitch.
        const auto end = std::llround(position + detector.latency_s() * kMicSampleRate) + 1;
        const auto start = static_cast<std::int64_t>(clock.samples() - count);
        while (consumed < count && start + static_cast<std::int64_t>(consumed) < end)
            window.push(mono[consumed++]);
        // While a new mapping settles it can still move back a little; the
        // times handed out wait for it instead of going back with it.
        last_time_us = std::max(last_time_us,
                                static_cast<std::int64_t>(std::llround(clock.time_us(position))));
        frames[frame_count++] = {
            last_time_us,
            pitch.hz,
            pitch.confidence,
            pitch.rms_db,
            pitch.voiced,
            pitch.rms_db >= detector.config().silence_db ? window.profile() : Spectrum{}};
    }
    while (consumed < count)
        window.push(mono[consumed++]);
}

} // namespace hui::audio
