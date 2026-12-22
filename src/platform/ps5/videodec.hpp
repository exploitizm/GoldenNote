// youtube-tv - PS5 hardware video decode (Videodec2) session.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The console's fixed-function media decoder has no first-party public API.
// This header is the whole surface the player sees; videodec.cpp holds the
// session and cites the public, hardware-verified ABI it is built against (see
// the long note there). Two things a caller can rely on:
//
//   * videodec_supports() says which codecs have a console-proven decode path;
//   * an open()/decode() failure always names the step that stopped it, so a
//     fallback to the software decoder can log exactly where hardware stands.

#pragma once

#include "yt/types.hpp"

#include <atomic>
#include <cstring>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace hui::ps5
{

// How many entry points this app imports from libSceVideodec2 (the address
// table in videodec.cpp). The startup log reports the bound subset against it.
inline constexpr int kVideodecImportCount = 26;

// How many of those imports the loader bound, 0..26. On the console this is the
// first answer to "is libSceVideodec2 reachable for a homebrew title?"; 0 means
// every later step would have to call a null pointer, which this file never
// does. videodec_probe.cpp logs it once at startup.
int videodec_imports_reachable();

// Whether the app integrates this codec with Videodec2.
bool videodec_supports(yt::Codec codec);

// CPU-readable linear NV12 inside one of the session's output slots. A
// returned picture (slot >= 0) stays valid, and its slot stays out of the
// decoder's reach, until release_picture(slot) hands it back. The player keeps
// queued pictures in place this way instead of copying them out.
struct DecodedPicture
{
    std::uint8_t *y = nullptr;
    std::uint8_t *uv = nullptr;
    int width = 0;
    int height = 0;
    int pitch = 0;
    int slot = -1;
};

namespace detail
{
// One service-thread session at a time, including setup and teardown. Keep the
// largest flexible mapping until process exit. ReleaseFlexibleMemory reported
// success on the console but exhausted the pool after two previews.
class DecoderWorkspace
{
  public:
    bool claim()
    {
        return !busy.test_and_set(std::memory_order_acquire);
    }
    void release()
    {
        busy.clear(std::memory_order_release);
    }

    // Only the claimant may prepare memory. Drop the old range before growing
    // so that the flexible pool never has to hold both sizes at once.
    template <typename Map, typename Unmap> void *prepare(std::size_t bytes, Map map, Unmap unmap)
    {
        if (bytes > capacity)
        {
            if (base && !unmap(base, capacity))
                return nullptr;
            base = map(bytes);
            capacity = base ? bytes : 0;
        }
        if (base)
            std::memset(base, 0, bytes);
        return base;
    }

    std::size_t size() const
    {
        return capacity;
    }

  private:
    std::atomic_flag busy{};
    void *base = nullptr;
    std::size_t capacity = 0;
};
} // namespace detail

// One session owns the direct regions and borrows the process CPU workspace.
class HardwareDecoder
{
  public:
    // All special members are defined out of line: the session is a pimpl, so a
    // translation unit that only holds a HardwareDecoder (the player) must not
    // instantiate the deleter of an incomplete type.
    HardwareDecoder();
    HardwareDecoder(HardwareDecoder &&) noexcept;
    HardwareDecoder &operator=(HardwareDecoder &&) noexcept;
    HardwareDecoder(const HardwareDecoder &) = delete;
    HardwareDecoder &operator=(const HardwareDecoder &) = delete;
    ~HardwareDecoder();

    // Creates the session for one codec/resolution. On failure *error names the
    // step (and the decoder library's return value); the object stays closed.
    bool open(yt::Codec codec, int width, int height, std::string *error);
    bool ready() const;
    // Success can leave out.y null while the decoder buffers pictures.
    bool decode(const std::uint8_t *data, std::size_t size, std::int64_t pts, DecodedPicture &out,
                std::string *error);
    bool flush(DecodedPicture &out, std::string *error);
    // Resets the decoder. Pictures the caller still holds stay held: release
    // them (before or after) as usual.
    bool reset(std::string *error);
    void close();

    // Returns a picture's slot to the decoder. Safe to call from a thread other
    // than the one decoding (the render thread releases what it presented);
    // every other member must stay on one thread at a time.
    void release_picture(int slot);
    // Output slots neither the decoder nor the caller holds right now.
    int free_slots() const;
    // Output slots the caller holds (returned and not yet released).
    int held_by_caller() const;
    // Output slots this session owns in total (0 while closed).
    int slot_count() const;

  private:
    struct Session;
    std::unique_ptr<Session> m_session;
};

} // namespace hui::ps5
