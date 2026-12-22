// GoldenNote - Route local and network microphones on the frame thread.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/voice_input.hpp"
#include "core/settings.hpp"
#include <algorithm>
#include <utility>

namespace hui::audio
{
VoiceInput::Label VoiceInput::label_parts(int src) const
{
    if (src == none)
        return {"None", {}};
    if (src >= 0)
        return {"Phone " + std::to_string(src + 1), {}};
    if (set_ != nullptr)
        return {set_->slot(slot(src)).name, set_->slot(slot(src)).suffix};
#if defined(__PS4__)
    return {"Headset", {}};
#else
    return {"Controller", {}};
#endif
}
VoiceState VoiceInput::status(int src) const
{
    if (src < 0)
        return present(src) ? locals_[slot(src)]->state : VoiceState::none;
    const auto &p = phones_.phones[src];
    // A sleeping browser may still answer WebSocket pings.
    return p.connected && (!p.frames || now_us() - p.last_seen_ns / 1000 < 1500000)
               ? VoiceState::connected
               : VoiceState::none;
}
float VoiceInput::meter(int src) const
{
    if (src < 0)
        return present(src) ? locals_[slot(src)]->level : 0;
    return status(src) == VoiceState::connected ? voice_level(phones_.phones[src].db) : 0;
}
std::span<const VoiceFrame> VoiceInput::frames(size_t i) const
{
    int src = source(i);
    if (src < 0)
    {
        if (!present(src))
            return {};
        const auto &local = *locals_[slot(src)];
        return {local.frames.data(), local.frame_count};
    }
    const auto &p = inputs_[src];
    return {p.frames.data(), p.count};
}
int VoiceInput::delay(int src, int fallback) const
{
    const int saved = src >= 0 ? inputs_[src].saved : named(src) ? locals_[slot(src)]->saved : -1;
    return saved >= 0 ? saved : fallback;
}
void VoiceInput::save(int src, int ms)
{
    if (ms < Settings::kMinDelay || ms > Settings::kMaxDelay)
        return;
    if (named(src))
        locals_[slot(src)]->saved = ms;
    if (src < 0)
        return;
    inputs_[src].saved = ms;
    if (server_)
        server_->save(src, generation(src), ms);
}
void VoiceInput::forget(int src)
{
    if (named(src))
        locals_[slot(src)]->saved = -1;
    if (src < 0)
        return;
    inputs_[src].saved = -1;
    if (server_)
        server_->save(src, generation(src), net::Server::kForget);
}
void VoiceInput::measure(unsigned phones)
{
    if (server_)
        server_->calibrate(phones);
}
void VoiceInput::launch()
{
    server_ = std::make_unique<net::Server>();
    server_->hold_places(held_);
    phones_.state = net::ServerState::starting;
    if (server_->start(config_) != 0)
    {
        phones_.state = net::ServerState::failed;
        server_.reset();
    }
}
void VoiceInput::start_phones(const net::ServerConfig &config)
{
    if (server_ && !stopping_)
        return;
    config_ = config;
    if (stopping_)
    {
        // Two at once would fight over the port, and the link would change its number.
        again_ = true;
        phones_.state = net::ServerState::starting;
    }
    else
        launch();
}
void VoiceInput::stop_phones(bool wait)
{
    again_ = false;
    if (server_)
    {
        server_->request_stop();
        stopping_ = !wait;
        if (wait)
            server_.reset();
    }
    phones_ = {};
    phones_.state = net::ServerState::stopped;
    // The phones are gone for good: the next ones are new ones. A local microphone stays where
    // somebody put it, and comes back if a phone took its place.
    for (int &source : places_.sources)
        if (source >= 0)
            source = none;
    for (int phone = 0; phone < int(net::kMaxPhones); ++phone)
        places_.chosen[index(phone)] = false;
    for (std::size_t i = 0; i < kLocals; ++i)
        if (const int src = local(i); present(src) && !chosen(src))
            place(src);
    settle();
    ++changes_;
    for (auto &p : inputs_)
    {
        p.count = 0;
        p.saved = -1;
        p.placed = p.offered = false;
    }
    read_count_ = 0;
}
void VoiceInput::hold_places(bool on)
{
    held_ = on;
    if (server_)
        server_->hold_places(on);
    place_phones();
}
void VoiceInput::sync(const net::ServerStatus &status)
{
    for (std::size_t i = 0; i < kSingers; ++i)
    {
        if (status.phones[i].generation == phones_.phones[i].generation)
            continue;
        inputs_[i].saved = status.phones[i].saved_ms;
        inputs_[i].count = 0;
        inputs_[i].offered = false;
        place_again(i);
    }
    phones_ = status;
    place_phones();
}
void VoiceInput::place_phones()
{
    for (std::size_t i = 0; i < kSingers && !held_; ++i)
    {
        if (!phones_.phones[i].used || inputs_[i].placed)
            continue;
        inputs_[i].placed = true;
        settle();
        ++changes_;
        // Only a controller nobody chose for yields to a phone (D-035), or a computer's standard
        // microphone. One that the player has added was chosen by that.
        if (const int at = singer(controller);
            at != not_singing && !chosen(controller) && !named(controller))
            places_.sources[at] = none;
        place(static_cast<int>(i));
    }
    if (!server_)
        return;
    for (std::size_t i = 0; i < kSingers; ++i)
    {
        if (!phones_.phones[i].used)
            continue;
        const int at = singer(static_cast<int>(i));
        server_->assign(static_cast<int>(i), at == not_singing ? net::Server::kNotSinging : at + 1);
    }
}
// The next free singer's place, if it has none.
void VoiceInput::place(int src)
{
    auto &sources = places_.sources;
    if (singer(src) != not_singing)
        return;
    const auto free = std::find(sources.begin(), sources.end(), none);
    if (free != sources.end())
        *free = src;
}
void VoiceInput::leave(int src)
{
    if (const int at = singer(src); at != not_singing)
        places_.sources[at] = none;
    places_.chosen[index(src)] = false;
}
// Another phone has this slot now. It inherits a singer's place, but not a choice that was
// made for the one before: then it is placed like any phone that joins.
void VoiceInput::place_again(std::size_t phone)
{
    places_.chosen[index(static_cast<int>(phone))] = false;
    inputs_[phone].placed = false;
}
int VoiceInput::singer(int src) const
{
    const auto &sources = places_.sources;
    const auto at = std::find(sources.begin(), sources.end(), src);
    return src == none || at == sources.end() ? not_singing
                                              : static_cast<int>(at - sources.begin());
}
bool VoiceInput::assign(int src, int singer)
{
    if (held_ || !present(src) || singer < not_singing || singer >= int(kSingers) ||
        singer == this->singer(src))
        return false;
    if (moving_ != src)
        before_ = places_;
    moving_ = src;
    places_ = before_;
    auto &sources = places_.sources;
    const int from = this->singer(src);
    const int other = singer == not_singing ? none : sources[singer];
    if (from != not_singing)
        sources[from] = none;
    if (singer != not_singing)
        sources[singer] = src;
    if (other != none && other != src)
    {
        if (from != not_singing)
            sources[from] = other;
        // Pushed out isn't chosen: the controller comes back once the phones are gone.
        places_.chosen[index(other)] = from != not_singing;
    }
    places_.chosen[index(src)] = true;
    ++changes_;
    place_phones();
    return true;
}
void VoiceInput::cycle(size_t at)
{
    if (at >= kSingers || held_)
        return;
    const int current = places_.sources[at];
    // Nobody, the local ones, the phones, and round again.
    constexpr int kLast = int(kLocals + net::kMaxPhones);
    const auto nth = [](int n) {
        return n == 0 ? none : n <= int(kLocals) ? local(size_t(n - 1)) : n - 1 - int(kLocals);
    };
    int n = 0;
    while (nth(n) != current)
        ++n;
    int next = none;
    do
    {
        n = n == kLast ? 0 : n + 1;
        next = nth(n);
    } while (next != none && !present(next));
    settle();
    if (next != none)
        assign(next, int(at));
    else
        assign(current, not_singing);
    settle();
}
void VoiceInput::take_note(const net::NoteFrame &note)
{
    if (!listening_ || note.phone < 0 || note.phone >= int(kSingers) ||
        note.generation != generation(note.phone))
        return;
    auto &p = inputs_[note.phone];
    const std::int64_t us = note.time_ns / 1000;
    if (us <= p.last_us || p.count + 2 > p.frames.size())
        return;
    // Half of its 10 ms to either side. The phone's clock is followed in small steps, so two
    // notes can be a little closer than that: times still only rise. A lost note leaves the
    // gap it is.
    constexpr std::int64_t kQuarter = 2500;
    const bool voiced = note.hz > 0;
    VoiceFrame frame{us - kQuarter, note.hz, voiced ? 1.f : 0.f, note.db, voiced};
    if (frame.time_us > p.last_us + kQuarter)
        p.frames[p.count++] = frame;
    frame.time_us = us + kQuarter;
    p.frames[p.count++] = frame;
    p.last_us = us;
}
void VoiceInput::poll_phones()
{
    for (auto &p : inputs_)
        p.count = 0;
    read_count_ = std::exchange(given_, 0);
    if (!server_)
        return;
    read_count_ = 0;
    if (stopping_)
    {
        if (!server_->finished())
            return;
        stopping_ = false;
        server_.reset(); // its thread has ended, so this doesn't wait
        if (again_)
        {
            again_ = false;
            launch();
        }
        return;
    }
    sync(server_->status());
    net::NoteFrame note;
    for (size_t i = 0; i < net::kNoteRing && server_->pop(note); ++i)
        take_note(note);
    while (read_count_ < readings_.size() && server_->read(readings_[read_count_]))
        ++read_count_;
}
} // namespace hui::audio
