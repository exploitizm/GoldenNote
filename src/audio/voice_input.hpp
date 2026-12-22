// GoldenNote - What the singers' microphones say: state, level and timed pitch frames.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Polled once per frame on the frame thread; platform-neutral. It allocates in
// its constructor only, and when a computer gets another microphone (never while somebody
// sings).
//
// Every microphone has a clock, a ring and a detector of its own, so it doesn't matter in which
// order their grains come.
//
// What VoiceFrame::time_us is, and is not:
//  - It is when the sound was captured, at the centre of the analysed window,
//    on the source's monotonic clock. The pitch detector's own delay is already
//    taken out (karaoke::PitchFrame::t_s, D-021): never subtract
//    PitchDetector::latency_s() from it.
//  - The round trip from the speakers through the air into the microphone
//    (280 ms until calibrated, D-025) is NOT taken out. That belongs to scoring,
//    which alone knows what the singer was hearing.

#pragma once

#include "audio/mic_clock.hpp"
#include "audio/spectrum.hpp"
#include "audio/mic_set.hpp"
#include "audio/mic_source.hpp"
#include "karaoke/pitch.hpp"
#include "net/server.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace hui::audio
{

enum class VoiceState : std::uint8_t
{
    none,      // no microphone, or it delivers nothing
    muted,     // muted by the player, or taken away by the console for now
    connected, // sound passes
};

// The state for a sceAudioInGetSilentState value. The values are read as bit
// flags, as measured on a PS5: 1 = no microphone; 4 = muted; 6 was seen after
// the PS button. Any other bit counts as muted.
VoiceState voice_state(std::int32_t silent);

// The level shown for a loudness in dBFS (RMS): -45 is 0, -6 is 1. The
// DualSense mic is hot: speech sits around -8 dBFS.
float voice_level(float dbfs);

// One pitch estimate, every 5 ms while listening. Scoring counts on that step, so a
// phone's note, which comes every 10 ms, is handed out as two frames around its time.
struct VoiceFrame
{
    std::int64_t time_us = 0; // capture time; see the top of this file
    float hz = 0.0f;          // best estimate; 0 in silence
    float confidence = 0.0f;  // 0..1
    float rms_db = -120.0f;
    bool voiced = false; // a pitch was found
    Spectrum spectrum{};
};

// Optional frame-thread tap. The span expires on return.
struct MicListener
{
    virtual void samples(int source, std::span<const float> mono, std::int64_t first_us,
                         VoiceState state) = 0;

  protected:
    ~MicListener() = default;
};

class VoiceInput
{
  public:
    static constexpr std::size_t kSingers = app::kMaxSingers;
    // A console has one local microphone, the controller's. A computer has up to four.
    static constexpr std::size_t kLocals = MicTable::kSlots;
    static constexpr std::size_t kInputs = kLocals + net::kMaxPhones;

    VoiceInput();

    // The microphone to read, or nullptr for none. Not owned; it must stay
    // until it is replaced. If it has a set(), that says which microphones there are.
    void set_source(MicSource *source);
    // Null on a console.
    const MicSet *mics() const
    {
        return set_;
    }

    // Takes every waiting grain. Call once per frame, before reading the rest.
    void poll();
    void set_listener(MicListener *listener)
    {
        listener_ = listener;
    }
    bool has_listener() const
    {
        return listener_ != nullptr;
    }
    // The microphone's clock, which is the monotonic one the phones' times are on too. It
    // runs without a microphone as well.
    std::int64_t now_us() const
    {
        return source_ ? source_->now_us() : net::monotonic_ns() / 1000;
    }

    // Pitch costs CPU time, so it runs only while someone wants it. Turning it
    // on starts with a clean detector; repeating the current value does nothing.
    void set_listening(bool on);
    bool listening() const
    {
        return listening_;
    }

    // Phone indices are stable across reloads. Negative values are local sources: -1 is the
    // first, the controller's on a console, and -3 to -5 are the others of a computer.
    static constexpr int controller = -1, none = -2;
    static constexpr int local(std::size_t slot)
    {
        return slot == 0 ? controller : none - static_cast<int>(slot);
    }
    static constexpr bool is_local(int source)
    {
        return source < 0 && source != none && source >= local(kLocals - 1);
    }
    static constexpr std::size_t slot(int source)
    {
        return source == controller ? 0 : static_cast<std::size_t>(none - source);
    }
    // For arrays with one entry per input: the controller, the phones, the other local ones.
    static constexpr std::size_t index(int source)
    {
        return source >= controller ? static_cast<std::size_t>(source + 1)
                                    : net::kMaxPhones + slot(source);
    }
    int source(size_t singer) const
    {
        return singer < kSingers ? places_.sources[singer] : none;
    }
    // The singer a source sings as, or not_singing.
    static constexpr int not_singing = -1;
    int singer(int source) const;
    // Gives a source to a singer, or to nobody. Who was there takes the old place of this
    // one. What was chosen stays while the game runs (D-039); a source nobody chose for
    // follows D-035. While the same source is moved on, the others are counted from where they
    // were before, so that passing a singer by leaves them alone, until settle(). False:
    // nothing changed, because somebody sings (hold_places) or there is no such source.
    bool assign(int source, int singer);
    void settle()
    {
        moving_ = none;
    }
    // The next source for this singer.
    void cycle(size_t singer);
    bool chosen(int source) const
    {
        return source != none && places_.chosen[index(source)];
    }
    // Goes up whenever somebody gets another place.
    unsigned changes() const
    {
        return changes_;
    }
    // A local one counts as there without a microphone too: status() tells.
    bool present(int source) const
    {
        return is_local(source) ? locals_[slot(source)] && locals_[slot(source)]->present
                                : source >= 0 && phones_.phones[source].used;
    }
    // Local microphones that are there in this sense.
    std::size_t local_count() const;
    // Whether the player chose this very microphone, so that it has a delay of its own.
    bool named(int source) const
    {
        return is_local(source) && present(source) && locals_[slot(source)]->named;
    }
    // A chosen microphone that isn't plugged in.
    bool unplugged(int source) const
    {
        return named(source) && set_ != nullptr && set_->slot(slot(source)).device == 0;
    }
    // A phone that is connected but has never sent a note: its button wasn't tapped yet.
    bool not_started(int source) const
    {
        return source >= 0 && phones_.phones[source].connected && !phones_.phones[source].frames;
    }
    // Where room is short, the name is cut and the suffix stays.
    struct Label
    {
        std::string name, suffix;
    };
    Label label_parts(int source) const;
    std::string label(int source) const
    {
        const Label parts = label_parts(source);
        return parts.name + parts.suffix;
    }
    // For the log: what it is, never its name.
    static const char *kind(int source)
    {
        constexpr const char *others[] = {"microphone 2", "microphone 3", "microphone 4"};
        return source >= 0            ? "phone"
               : source == controller ? "controller"
               : is_local(source)     ? others[slot(source) - 1]
                                      : "none";
    }
    VoiceState state(size_t singer) const
    {
        return status(source(singer));
    }
    float level(size_t singer) const
    {
        return meter(source(singer));
    }
    VoiceState status(int source) const;
    float meter(int source) const;
    std::span<const VoiceFrame> frames(size_t singer) const;
    int delay(int source, int fallback) const;
    unsigned generation(int source) const
    {
        return source >= 0                                 ? phones_.phones[source].generation
               : is_local(source) && locals_[slot(source)] ? locals_[slot(source)]->generation
                                                           : 0;
    }
    // For a phone, or a microphone the player chose. The latter's is kept in the settings, which
    // the caller changes too.
    void save(int source, int ms);
    // Back to not calibrated, on the phone too.
    void forget(int source);
    bool calibrated(int source) const
    {
        return delay(source, -1) >= 0;
    }
    // Whether song setup has offered to calibrate this one; it does so once.
    bool offered(int source) const
    {
        return source >= 0 ? inputs_[source].offered : locals_[slot(source)]->offered;
    }
    void set_offered(int source)
    {
        (source >= 0 ? inputs_[source].offered : locals_[slot(source)]->offered) = true;
    }
    // Neither waits: a server that is still closing finishes in the background, and one
    // started meanwhile follows it. Only quitting waits for its thread.
    void start_phones(const net::ServerConfig &config);
    void stop_phones(bool wait = false);
    const net::ServerStatus &phones() const
    {
        return phones_;
    }
    void sync(const net::ServerStatus &status);
    // While somebody sings nobody gets another source and no phone another owner. Phones
    // that join meanwhile take their places when this is let go.
    void hold_places(bool on);
    // One note of a phone, for this frame's frames().
    void take_note(const net::NoteFrame &note);
    // Bit n: phone n reports what it hears at the click's pitch.
    void measure(unsigned phones);
    // What a phone measured, for the next poll()'s tones(). Only without a server, which
    // brings them itself.
    void take_reading(const net::Reading &reading)
    {
        if (given_ < readings_.size())
            readings_[given_++] = reading;
    }
    std::span<const net::Reading> tones() const
    {
        return {readings_.data(), read_count_};
    }
    // Times the analysis started over because audio was lost.
    std::uint64_t restarts() const;

  private:
    // A poll takes at most one ring of grains. A grain is 256 samples and a
    // pitch frame comes every 240, so this many frames always fit.
    static constexpr std::size_t kMaxFrames = kMicRingGrains * 2;

    // After a stall all waiting notes can be one phone's.
    static constexpr std::size_t kPhoneFrames = 2 * net::kNoteRing;
    struct Phone
    {
        std::vector<VoiceFrame> frames = std::vector<VoiceFrame>(kPhoneFrames);
        size_t count = 0;
        int saved = -1;
        bool placed = false; // has been given a singer's place once
        bool offered = false;
        std::int64_t last_us = -1; // newest note
    };
    std::array<Phone, kSingers> inputs_{};
    struct Places
    {
        std::array<int, kSingers> sources{};
        std::array<bool, kInputs> chosen{}; // by index()
    };
    Places places_{};
    Places before_{};   // when moving_ was first moved
    int moving_ = none; // the source assign() moved last
    unsigned changes_ = 0;
    std::unique_ptr<net::Server> server_;
    net::ServerStatus phones_{};
    std::vector<net::Reading> readings_ = std::vector<net::Reading>(net::kReadingRing);
    size_t read_count_ = 0, given_ = 0;
    bool held_ = false;
    bool stopping_ = false; // server_ is closing
    bool again_ = false;    // and shall start anew after that
    net::ServerConfig config_{};
    void launch();
    void place_phones();
    void place_again(std::size_t phone);
    void poll_phones();
    void sync_mics();
    void place(int source);
    void leave(int source);

    // One local microphone.
    struct Local
    {
        Local() : detector(::karaoke::PitchConfig{})
        {
        }
        void reset(MicSource *from);
        void restart();
        // Counts the grain and brings the level up to date. False if it holds nothing.
        bool take(const MicGrain &grain, std::span<float> mono);
        void measure(const float *mono, std::size_t count);
        void analyse(const float *mono, std::size_t count);

        MicSource *source = nullptr;
        bool present = false;
        bool named = false; // chosen by the player, with a delay of its own
        bool offered = false;
        int saved = -1;
        unsigned generation = 0; // goes up when another microphone has this slot
        MicChoice mic;

        MicClock clock;
        SpectrumWindow window;
        ::karaoke::PitchDetector detector;
        std::uint64_t pitch_start = 0; // clock position of the detector's first sample
        bool heard = false;            // a grain came since the source was set
        std::uint64_t last_serial = 0;
        std::int64_t last_heard_us = 0;
        std::int64_t last_time_us = 0; // newest frame's time, ever
        std::uint64_t restarts = 0;

        VoiceState state = VoiceState::none;
        float power = 0.0f; // smoothed mean square
        float level = 0.0f;
        std::array<VoiceFrame, kMaxFrames> frames{};
        std::size_t frame_count = 0;
    };
    void poll_local(std::size_t slot);

    MicListener *listener_ = nullptr;
    MicSource *source_ = nullptr;
    MicSet *set_ = nullptr;
    unsigned set_revision_ = 0;
    MicGrain grain_; // the one being read
    std::array<float, kMicGrainFrames> mono_{};
    bool listening_ = false;
    // The first is always there. The others are made when a computer first has so many.
    std::array<std::unique_ptr<Local>, kLocals> locals_;
};

} // namespace hui::audio
