// youtube-tv - PS5 hardware video decode (Videodec2) session.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// READ THIS BEFORE TRUSTING A LINE BELOW.
//
// The argument layouts of libSceVideodec2 are no longer a reconstruction. The
// structs, constants and call order below are the ones EVO-PLAYER-PS5 published
// after running them on hardware (PS5 12.70, 2026-09-01; a 1080p H.264 IDR to a
// valid NV12 frame, every call rc=0). Sources, both public:
//
//   * projects/evoplayer/media/include/sce/sce_videodec2.h
//     (EVO-PLAYER-PS5, sainsaji) - struct layouts, codec/level constants, the
//     memory-typing crib;
//   * docs/evo-pro/videodec2-abi.md - the exact bring-up sequence and the
//     per-region protection table.
//
// They in turn transcribe blackbearreloaded/ProsperoLight, the production
// Moonlight client that decodes on the VCN block, and the sequence was
// re-confirmed by an on-console self-test. docs/HARDWARE_DECODE.md in this repo
// documents the proven *behaviour*; these references supply the layouts that
// document deliberately leaves out.
//
// The verified session order is:
//
//   QueryComputeMemoryInfo -> AllocateComputeQueue -> (config) ->
//   QueryDecoderMemoryInfo -> map each returned region -> CreateDecoder ->
//   Reset -> Decode/Flush -> DeleteDecoder.
//
// The same references show that the library's own InitLibrary/MapDirectMemory
// path is NOT what the proven bring-up uses: it maps every region itself with
// the kernel direct-memory family (type 12, 16 KiB alignment) and the CPU
// workspace with named flexible memory. This file does the same, so no call
// below passes a guessed argument shape.
//
// Initialization and failures are logged. The per-frame path logs its first
// submission and output, so logging does not compete with playback.

#include "platform/ps5/videodec.hpp"

#include "platform/ps5/system.hpp"
#include "platform/ps5/preview_stress.hpp"

#include <cerrno>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <cstdio>
#include <string>
#include <utility>

extern "C"
{
    int sceSysmoduleLoadModule(std::uint16_t id);
    std::size_t sceKernelGetDirectMemorySize();
    int sceKernelAllocateDirectMemory(std::int64_t search_start, std::int64_t search_end,
                                      std::size_t length, std::size_t alignment, int memory_type,
                                      std::int64_t *physical_address);
    int sceKernelMapDirectMemory(void **address, std::size_t length, int protection, int flags,
                                 std::int64_t physical_address, std::size_t alignment);
    int sceKernelReleaseDirectMemory(std::int64_t address, std::size_t length);
    int sceKernelMapNamedFlexibleMemory(void **address, std::size_t length, int protection,
                                        int flags, const char *name);
    int munmap(void *address, std::size_t length);
}

namespace hui::ps5
{

namespace
{

// ---------------------------------------------------------------------------
// The 26 imports, moved here from videodec_probe.cpp.

// Signatures are deliberately absent: only the addresses matter. The "shape"
// section below casts each address to the prototype this file calls it with,
// which keeps every name in one table and makes the reachability count real.
extern "C"
{
    void sceVideodec2InitLibrary();
    void sceVideodec2TermLibrary();
    void sceVideodec2QueryLibraryInfo();
    void sceVideodec2QueryDecoderInfo();
    void sceVideodec2CreateDecoder();
    void sceVideodec2CreateDecoderBid();
    void sceVideodec2CreateHevcDecoder();
    void sceVideodec2DeleteDecoder();
    void sceVideodec2PresetDecoderConfigInfo();
    void sceVideodec2PresetDecoderConfigInfoAvc();
    void sceVideodec2PresetDecoderConfigInfoHevc();
    void sceVideodec2PresetDecoderConfigInfoVp9();
    void sceVideodec2QueryDecoderMemoryInfo();
    void sceVideodec2QueryHevcDecoderMemoryInfo();
    void sceVideodec2QueryComputeMemoryInfo();
    void sceVideodec2AllocateComputeQueue();
    void sceVideodec2ReleaseComputeQueue();
    void sceVideodec2MapDirectMemory();
    void sceVideodec2MapMemory();
    void sceVideodec2Decode();
    void sceVideodec2Flush();
    void sceVideodec2Reset();
    void sceVideodec2GetPictureInfo();
    void sceVideodec2GetAvcPictureInfo();
    void sceVideodec2GetHevcPictureInfo();
    void sceVideodec2GetVp9PictureInfo();
}

using Symbol = void (*)();

// Read imported addresses at runtime after the decoder system module loads.
// Static function-address initializers use R_X86_64_64 relocations, which left
// every entry empty on the console. Runtime reads use the loader's GOT slots.
Symbol kDecoderImports[kVideodecImportCount]{};

void refresh_decoder_imports()
{
    kDecoderImports[0] = &sceVideodec2InitLibrary;
    kDecoderImports[1] = &sceVideodec2TermLibrary;
    kDecoderImports[2] = &sceVideodec2QueryLibraryInfo;
    kDecoderImports[3] = &sceVideodec2QueryDecoderInfo;
    kDecoderImports[4] = &sceVideodec2CreateDecoder;
    kDecoderImports[5] = &sceVideodec2CreateDecoderBid;
    kDecoderImports[6] = &sceVideodec2CreateHevcDecoder;
    kDecoderImports[7] = &sceVideodec2DeleteDecoder;
    kDecoderImports[8] = &sceVideodec2PresetDecoderConfigInfo;
    kDecoderImports[9] = &sceVideodec2PresetDecoderConfigInfoAvc;
    kDecoderImports[10] = &sceVideodec2PresetDecoderConfigInfoHevc;
    kDecoderImports[11] = &sceVideodec2PresetDecoderConfigInfoVp9;
    kDecoderImports[12] = &sceVideodec2QueryDecoderMemoryInfo;
    kDecoderImports[13] = &sceVideodec2QueryHevcDecoderMemoryInfo;
    kDecoderImports[14] = &sceVideodec2QueryComputeMemoryInfo;
    kDecoderImports[15] = &sceVideodec2AllocateComputeQueue;
    kDecoderImports[16] = &sceVideodec2ReleaseComputeQueue;
    kDecoderImports[17] = &sceVideodec2MapDirectMemory;
    kDecoderImports[18] = &sceVideodec2MapMemory;
    kDecoderImports[19] = &sceVideodec2Decode;
    kDecoderImports[20] = &sceVideodec2Flush;
    kDecoderImports[21] = &sceVideodec2Reset;
    kDecoderImports[22] = &sceVideodec2GetPictureInfo;
    kDecoderImports[23] = &sceVideodec2GetAvcPictureInfo;
    kDecoderImports[24] = &sceVideodec2GetHevcPictureInfo;
    kDecoderImports[25] = &sceVideodec2GetVp9PictureInfo;
}

enum ImportIndex : std::size_t
{
    kInitLibrary = 0,
    kTermLibrary,
    kQueryLibraryInfo,
    kQueryDecoderInfo,
    kCreateDecoder,
    kCreateDecoderBid,
    kCreateHevcDecoder,
    kDeleteDecoder,
    kPresetDecoderConfigInfo,
    kPresetDecoderConfigInfoAvc,
    kPresetDecoderConfigInfoHevc,
    kPresetDecoderConfigInfoVp9,
    kQueryDecoderMemoryInfo,
    kQueryHevcDecoderMemoryInfo,
    kQueryComputeMemoryInfo,
    kAllocateComputeQueue,
    kReleaseComputeQueue,
    kMapDirectMemory,
    kMapMemory,
    kDecode,
    kFlush,
    kReset,
    kGetPictureInfo,
    kGetAvcPictureInfo,
    kGetHevcPictureInfo,
    kGetVp9PictureInfo,
    kImportCount,
};

static_assert(kImportCount == static_cast<std::size_t>(kVideodecImportCount),
              "the table and the header's import count must agree");

// ---------------------------------------------------------------------------
// Memory typing. docs/evo-pro/videodec2-abi.md §2 ("alloc_direct") and the
// memory-typing crib at the bottom of sce_videodec2.h:
//
//   alloc_direct(size, prot) =
//     sceKernelAllocateDirectMemory(0, limit, size, 0x4000, 12, &start)
//     sceKernelMapDirectMemory(&ptr, size, prot, 0, start, 0x4000)
//
//   | prot | meaning             | used for                                   |
//   | 0x33 | CPU r/w + GPU all   | decoder shared memory, AU and frame pools  |
//   | 0x32 | CPU w   + GPU all   | decoder GPU workspace                      |
//   | 0x03 | flexible, CPU r/w   | decoder cpu workspace (named flexible)     |
//
// ProsperoWeb maps the frame pool CPU-readable for NV12 conversion.
constexpr std::size_t kDirectAlignment = 0x4000;
constexpr int kDirectMemoryType = 12;
constexpr int kProtectionCpuGpu = 0x33;
constexpr int kProtectionGpu = 0x32;
constexpr int kProtectionFlexibleCpu = 0x03;

// Start with AVC. ProsperoWeb demonstrates CPU-readable NV12, caller-owned
// output slots, and direct-memory access units for streaming it on the PS5.
constexpr std::uint32_t kCodecAvc = 1;
// EVO-PLAYER-PS5 sce_videodec2.h: SceVideodec2Codec VP9 = 2382845 (0x00245BFD),
// accepted by CreateDecoder on hardware; its g_codec[] plays VP9 Profile 0 with
// profile 0 and max_level 41 (<= 1080p) / 51 (larger), NV12 out.
constexpr std::uint32_t kCodecVp9 = 2382845;
constexpr std::uint32_t kResourceCompute = 1;
constexpr std::size_t kMaxFrameSlots = 16;
constexpr std::size_t kAccessUnitSlots = 8;
constexpr std::size_t kAccessUnitBytes = 4u * 1024u * 1024u;
constexpr std::size_t kAccessUnitPadding = 64;

std::size_t align_up(std::size_t value, std::size_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

std::int32_t roundup16(int value)
{
    return static_cast<std::int32_t>((value + 15) & ~15);
}

// ---------------------------------------------------------------------------
// Structures. Field names and order are sce_videodec2.h's; the sizes are
// asserted against that header so a transcription slip fails the build instead
// of corrupting the console.

// sce_videodec2.h SceVideodec2DecoderConfigInfo. Everything the decoder needs
// except the memory pointers; resource_type = Compute is what selects the
// compute path, and compute_queue is the handle AllocateComputeQueue returned.
struct DecoderConfigInfo
{
    std::uint64_t this_size;
    std::uint32_t resource_type;
    std::uint32_t codec_type;
    std::uint32_t profile;
    std::uint32_t max_level;
    std::int32_t max_width;
    std::int32_t max_height;
    std::int32_t max_dpb_frames;  // -1 = decoder self-sizes
    std::uint32_t pipeline_depth; // verified depth 1
    std::uint64_t compute_queue;  // handle from AllocateComputeQueue
    std::uint64_t cpu_affinity;   // verified 0x3F (cores 0-5)
    std::int32_t cpu_priority;    // verified 700
    std::uint32_t optimize_progressive;
    std::uint32_t check_memory_type;
    std::uint32_t reserved;
};
static_assert(sizeof(DecoderConfigInfo) == 0x48, "videodec2 config layout");

// sce_videodec2.h SceVideodec2DecoderMemoryInfo. Filled by
// QueryDecoderMemoryInfo; the caller stores each mapped pointer back into it
// before CreateDecoder.
struct DecoderMemoryInfo
{
    std::uint64_t this_size;
    std::uint64_t cpu_memory_size;
    void *cpu_memory;
    std::uint64_t gpu_memory_size;
    void *gpu_memory;
    std::uint64_t cpu_gpu_memory_size;
    void *cpu_gpu_memory;
    std::uint64_t max_frame_buffer_size;
    std::uint32_t frame_buffer_alignment;
    std::uint32_t reserved;
};
static_assert(sizeof(DecoderMemoryInfo) == 0x48, "videodec2 memory-info layout");

// sce_videodec2.h SceVideodec2ComputeMemoryInfo / SceVideodec2ComputeConfigInfo:
// the compute queue's own memory and its pipe/queue selection.
struct ComputeMemoryInfo
{
    std::uint64_t this_size;
    std::uint64_t cpu_gpu_size;
    void *cpu_gpu;
};
static_assert(sizeof(ComputeMemoryInfo) == 0x18, "videodec2 compute-memory layout");

struct ComputeConfigInfo
{
    std::uint64_t this_size;
    std::uint16_t pipe_id;
    std::uint16_t queue_id;
    std::uint8_t check_memory_type;
    std::uint8_t reserved0;
    std::uint16_t reserved1;
};
static_assert(sizeof(ComputeConfigInfo) == 0x10, "videodec2 compute-config layout");

// sce_videodec2.h SceVideodec2InputData: one compressed Annex-B access unit.
struct InputData
{
    std::uint64_t this_size;
    const std::uint8_t *au_data;
    std::uint64_t au_size;
    std::uint64_t presentation_time;
    std::uint64_t decode_time;
    std::uint64_t attached_data;
};
static_assert(sizeof(InputData) == 0x30, "videodec2 input-data layout");

// sce_videodec2.h SceVideodec2FrameBuffer: the caller-owned frame slot offered
// to one decode call. accepted is the decoder's acknowledgement.
struct FrameBuffer
{
    std::uint64_t this_size;
    void *frame_buffer;
    std::uint64_t frame_buffer_size;
    std::uint8_t accepted;
    std::uint8_t reserved[7];
};
static_assert(sizeof(FrameBuffer) == 0x20, "videodec2 frame-buffer layout");

// sce_videodec2.h SceVideodec2OutputInfo: what one decode call produced.
// pitch is the luma stride in samples, pitch_bytes in bytes.
struct OutputInfo
{
    std::uint64_t this_size;
    std::uint8_t valid;
    std::uint8_t error;
    std::uint8_t picture_count;
    std::uint8_t padding;
    std::uint32_t codec_type;
    std::uint32_t frame_width;
    std::uint32_t frame_pitch;
    std::uint32_t frame_height;
    std::uint32_t reserved;
    void *frame_buffer;
    std::uint64_t frame_buffer_size;
    std::uint32_t frame_format;
    std::uint32_t frame_pitch_in_bytes;
};
static_assert(sizeof(OutputInfo) == 0x38, "videodec2 output-info layout");

// ---------------------------------------------------------------------------
// Prototypes. Each is the shape sce_videodec2.h publishes for that entry point.

using QueryComputeMemoryInfoFn = int (*)(ComputeMemoryInfo *memory);
using AllocateComputeQueueFn = int (*)(const ComputeConfigInfo *config,
                                       const ComputeMemoryInfo *memory, void **compute_queue);
using ReleaseComputeQueueFn = int (*)(void *compute_queue);
using QueryDecoderMemoryInfoFn = int (*)(const DecoderConfigInfo *config,
                                         DecoderMemoryInfo *memory);
using CreateDecoderFn = int (*)(const DecoderConfigInfo *config, const DecoderMemoryInfo *memory,
                                void **decoder_out);
using DeleteDecoderFn = int (*)(void *decoder);
using ResetFn = int (*)(void *decoder);
using DecodeFn = int (*)(void *decoder, const InputData *input, FrameBuffer *frame,
                         OutputInfo *output);
using FlushFn = int (*)(void *decoder, FrameBuffer *frame, OutputInfo *output);

// ---------------------------------------------------------------------------
// Step logging: every step of the sequence writes exactly one line with its
// name, its return value and how many imports the loader bound.

void log_step(const char *step, int result, int reachable)
{
    sys::log("[YTV] videodec2 %s: 0x%08x (imports %d/%d)", step, static_cast<unsigned>(result),
             reachable, kVideodecImportCount);
}

std::string step_error(const char *step, int result)
{
    char code[16];
    std::snprintf(code, sizeof(code), "0x%08x", static_cast<unsigned>(result));
    return std::string(step) + ": " + code;
}

void set_error(std::string *error, std::string message)
{
    if (error != nullptr)
        *error = std::move(message);
}

std::string unbound_error(int reachable)
{
    return "videodec2 imports not bound (" + std::to_string(reachable) + "/" +
           std::to_string(kVideodecImportCount) + ")";
}

// Runs one library step: never calls a null import, logs the step once, and on
// a negative result names the step in *error. Returns false when the caller
// must stop.
template <typename Fn, typename... Args>
bool call_step(const char *name, ImportIndex index, int reachable, std::string *error, Args... args)
{
    const Symbol slot = kDecoderImports[index];
    const auto fn = reinterpret_cast<Fn>(slot);
    if (fn == nullptr)
    {
        sys::log("[YTV] videodec2 %s: not bound (imports %d/%d)", name, reachable,
                 kVideodecImportCount);
        set_error(error, unbound_error(reachable));
        return false;
    }
    const int result = fn(args...);
    log_step(name, result, reachable);
    if (result < 0)
    {
        set_error(error, step_error(name, result));
        return false;
    }
    return true;
}

// One platform (sceKernel*) step: same logging, no import table.
bool platform_step(const char *name, int result, int reachable, std::string *error)
{
    log_step(name, result, reachable);
    if (result < 0)
    {
        set_error(error, step_error(name, result));
        return false;
    }
    return true;
}

bool unmap_region(const char *region, void *mapping, std::size_t bytes)
{
    const int result = munmap(mapping, bytes);
    const int code = result == 0 ? 0 : errno;
    sys::log("[YTV] videodec2 munmap[%s] %zu bytes: %d errno=%d", region, bytes, result, code);
    return result == 0;
}

void release_physical(const char *region, std::int64_t physical, std::size_t bytes)
{
    const int result = sceKernelReleaseDirectMemory(physical, bytes);
    sys::log("[YTV] videodec2 sceKernelReleaseDirectMemory[%s] %zu bytes: 0x%08x", region, bytes,
             static_cast<unsigned>(result));
}

// The verified direct-memory pair: allocate from the pool with type 12 and
// 16 KiB alignment, then map with the region's protection. Logs both calls and
// the resulting region so a console run can attribute a later failure.
bool alloc_direct(const char *region, std::size_t bytes, int protection, std::int64_t limit,
                  std::int64_t *physical, void **mapping, int reachable, std::string *error,
                  std::size_t alignment = kDirectAlignment)
{
    char step[64];
    std::snprintf(step, sizeof(step), "sceKernelAllocateDirectMemory[%s]", region);
    if (!platform_step(
            step,
            sceKernelAllocateDirectMemory(0, limit, bytes, alignment, kDirectMemoryType, physical),
            reachable, error))
        return false;

    std::snprintf(step, sizeof(step), "sceKernelMapDirectMemory[%s]", region);
    if (!platform_step(
            step, sceKernelMapDirectMemory(mapping, bytes, protection, 0, *physical, alignment),
            reachable, error))
    {
        release_physical(region, *physical, bytes);
        *mapping = nullptr;
        return false;
    }

    sys::log("[YTV] videodec2 region %s: %zu bytes direct type=%d prot=0x%02x", region, bytes,
             kDirectMemoryType, protection);
    return true;
}

detail::DecoderWorkspace workspace;

void *prepare_cpu_workspace(std::size_t bytes, int reachable, std::string *error)
{
    const bool reuse = bytes <= workspace.size();
    const auto map = [&](std::size_t size) -> void *
    {
        void *address = nullptr;
        const int result = sceKernelMapNamedFlexibleMemory(&address, size, kProtectionFlexibleCpu,
                                                           0, "YtvVdecCpu");
        if (!platform_step("sceKernelMapNamedFlexibleMemory", result, reachable, error) || !address)
        {
            sys::log("[YTV] videodec2 cpu map failed: %zu bytes 0x%08x", size,
                     static_cast<unsigned>(result));
            if (result >= 0)
                set_error(error, "sceKernelMapNamedFlexibleMemory: null mapping");
            return nullptr;
        }
        return address;
    };
    const auto unmap = [&](void *address, std::size_t size)
    {
        if (unmap_region("cpu", address, size))
            return true;
        set_error(error, "munmap: cannot grow CPU workspace");
        return false;
    };
    void *address = workspace.prepare(bytes, map, unmap);
    if (address)
        sys::log("[YTV] videodec2 cpu %s: %zu bytes (capacity %zu)", reuse ? "reused" : "mapped",
                 bytes, workspace.size());
    return address;
}

} // namespace

// ---------------------------------------------------------------------------
// The public surface.

int videodec_imports_reachable()
{
    int bound = 0;
    for (std::size_t index = 0; index < kImportCount; ++index)
    {
        if (kDecoderImports[index] != nullptr)
            ++bound;
    }
    return bound;
}

bool videodec_supports(yt::Codec codec)
{
    return codec == yt::Codec::avc || codec == yt::Codec::vp9;
}

// Session state: everything open() built and close() must undo. Defined here so
// the header stays free of the unverified structures above.
struct HardwareDecoder::Session
{
    void *decoder = nullptr;

    void *compute_queue = nullptr;
    void *compute_mapping = nullptr;
    std::int64_t compute_physical = 0;
    std::size_t compute_bytes = 0;

    void *gpu_mapping = nullptr;
    std::int64_t gpu_physical = 0;
    std::size_t gpu_bytes = 0;

    void *cpu_gpu_mapping = nullptr;
    std::int64_t cpu_gpu_physical = 0;
    std::size_t cpu_gpu_bytes = 0;

    void *frame_pool = nullptr;
    std::int64_t frame_physical = 0;
    std::size_t frame_pool_bytes = 0;
    std::size_t frame_slot_bytes = 0;
    std::size_t frame_slots = 0;
    // held: the decoder accepted the slot and has not returned it yet.
    // caller_held: the slot holds a returned picture the player has not
    // released. Only caller_held is touched from a second thread (the render
    // thread clears it), hence the atomics.
    std::array<bool, kMaxFrameSlots> held{};
    std::array<std::atomic<bool>, kMaxFrameSlots> caller_held{};
    void *au_pool = nullptr;
    std::int64_t au_physical = 0;
    std::size_t next_au = 0;
    int width = 0;
    int height = 0;
    bool submitted = false;
    bool reported_picture = false;

    bool submit(const InputData *input, DecodedPicture &picture, std::string *error);

    int reachable = 0;
};

HardwareDecoder::HardwareDecoder() = default;
HardwareDecoder::HardwareDecoder(HardwareDecoder &&) noexcept = default;
HardwareDecoder &HardwareDecoder::operator=(HardwareDecoder &&other) noexcept
{
    if (this != &other)
    {
        close();
        m_session = std::move(other.m_session);
    }
    return *this;
}

HardwareDecoder::~HardwareDecoder()
{
    close();
}

bool HardwareDecoder::open(yt::Codec codec, int width, int height, std::string *error)
{
    close();

    if (!videodec_supports(codec))
    {
        sys::log("[YTV] videodec2 open: no proven hardware path for %s", yt::codec_label(codec));
        set_error(error,
                  std::string("codec has no proven hardware path: ") + yt::codec_label(codec));
        return false;
    }
    if (width <= 0 || width > 3840 || height <= 0 || height > 2176)
    {
        sys::log("[YTV] videodec2 open: bad geometry %dx%d", width, height);
        set_error(error, "open: invalid picture size");
        return false;
    }

    m_session.reset(new (std::nothrow) Session());
    if (m_session == nullptr)
    {
        set_error(error, "open: no hardware decoder session memory");
        return false;
    }
    // Enforce the single-user invariant even in release builds and in the
    // stress test's deliberate overlap mode. Never disturb the current owner.
    if (!workspace.claim())
    {
        sys::log("[YTV] videodec2 open: CPU workspace already in use");
        set_error(error, "open: CPU workspace already in use");
        m_session.reset();
        return false;
    }

    // Keep loading on the worker, only when hardware playback is requested.
    // The module remains loaded for the lifetime of the app.
    static bool module_loaded = false;
    if (!module_loaded)
    {
        sys::log("[YTV] videodec2 loading system module 207");
        const int load_result = sceSysmoduleLoadModule(207);
        sys::log("[YTV] videodec2 sceSysmoduleLoadModule(207): 0x%08x",
                 static_cast<unsigned>(load_result));
        if (load_result < 0)
        {
            set_error(error, step_error("sceSysmoduleLoadModule(207)", load_result));
            close();
            return false;
        }
        module_loaded = true;
    }
    refresh_decoder_imports();

    Session &session = *m_session;
    session.width = width;
    session.height = height;
    session.reachable = videodec_imports_reachable();
    const int reachable = session.reachable;
    sys::log("[YTV] videodec2 open: %s %dx%d (imports %d/%d)", yt::codec_label(codec), width,
             height, reachable, kVideodecImportCount);

    // 1. Compute memory and its queue, before any decoder exists: query the
    //    need, map it with the compute protection, then take the queue handle
    //    the decoder config references.
    ComputeMemoryInfo compute{};
    compute.this_size = sizeof(ComputeMemoryInfo);
    if (!call_step<QueryComputeMemoryInfoFn>("sceVideodec2QueryComputeMemoryInfo",
                                             kQueryComputeMemoryInfo, reachable, error, &compute))
    {
        close();
        return false;
    }
    const std::size_t compute_bytes =
        align_up(static_cast<std::size_t>(compute.cpu_gpu_size), kDirectAlignment);
    if (compute_bytes == 0)
    {
        sys::log("[YTV] videodec2 sceVideodec2QueryComputeMemoryInfo: no compute memory");
        set_error(error, "sceVideodec2QueryComputeMemoryInfo: no compute memory reported");
        close();
        return false;
    }

    const std::int64_t limit = static_cast<std::int64_t>(sceKernelGetDirectMemorySize());
    if (!alloc_direct("compute", compute_bytes, kProtectionCpuGpu, limit, &session.compute_physical,
                      &session.compute_mapping, reachable, error))
    {
        close();
        return false;
    }
    session.compute_bytes = compute_bytes;
    compute.cpu_gpu = session.compute_mapping;
    compute.cpu_gpu_size = compute_bytes;

    ComputeConfigInfo queue_config{};
    queue_config.this_size = sizeof(ComputeConfigInfo);
    if (!call_step<AllocateComputeQueueFn>("sceVideodec2AllocateComputeQueue",
                                           kAllocateComputeQueue, reachable, error, &queue_config,
                                           &compute, &session.compute_queue))
    {
        close();
        return false;
    }
    if (session.compute_queue == nullptr)
    {
        sys::log("[YTV] videodec2 sceVideodec2AllocateComputeQueue: null queue");
        set_error(error, "sceVideodec2AllocateComputeQueue: null compute queue");
        close();
        return false;
    }
    sys::log("[YTV] videodec2 compute queue: %p (%zu bytes)", session.compute_queue, compute_bytes);

    // 2. The decoder configuration is built explicitly, not left to a preset:
    //    resource_type = Compute plus the queue handle, an explicit per-codec
    //    profile/level, and the geometry/depth this session fixes.
    const bool high_res = width > 1920 || height > 1088;
    const bool vp9 = codec == yt::Codec::vp9;

    DecoderConfigInfo config{};
    config.this_size = sizeof(DecoderConfigInfo);
    config.resource_type = kResourceCompute;
    if (vp9)
    {
        config.codec_type = kCodecVp9;
        config.profile = 0; // Profile 0: 8-bit 4:2:0, NV12 out
        config.max_level = high_res ? 51 : 41;
    }
    else
    {
        config.codec_type = kCodecAvc;
        config.profile = 100; // High covers the 8-bit 4:2:0 AVC profiles used here.
        config.max_level = high_res ? 52 : 51;
    }
    // Smaller maximum dimensions have been refused by Videodec2. VP9 codes in
    // 64-pixel superblocks, so its surface is padded to 64 (3840x2176 at 4K),
    // as EVO sizes it, within the decoder's 3840x2176 ceiling.
    int max_width = roundup16(width);
    int max_height = roundup16(height);
    if (vp9)
    {
        max_width = std::min((max_width + 63) & ~63, 3840);
        max_height = std::min((max_height + 63) & ~63, 2176);
    }
    config.max_width = std::max(max_width, 1920);
    config.max_height = std::max(max_height, 1088);
    config.max_dpb_frames = -1; // AutoFrameSetting, as the verified path passes it
    config.pipeline_depth = 1;  // proven depth, docs/HARDWARE_DECODE.md
    config.compute_queue = reinterpret_cast<std::uint64_t>(session.compute_queue);
    config.cpu_affinity = 0x3F; // cores 0-5, as the verified path passes it
    config.cpu_priority = 700;
    config.optimize_progressive = 1;
    config.check_memory_type = 0;
    sys::log("[YTV] videodec2 config: codec=%u profile=%u level=%u max=%dx%d resource=%u",
             static_cast<unsigned>(config.codec_type), static_cast<unsigned>(config.profile),
             static_cast<unsigned>(config.max_level), static_cast<int>(config.max_width),
             static_cast<int>(config.max_height), static_cast<unsigned>(config.resource_type));

    // 3. Query the decoder's own memory requirement for that configuration.
    DecoderMemoryInfo memory{};
    memory.this_size = sizeof(DecoderMemoryInfo);
    if (!call_step<QueryDecoderMemoryInfoFn>("sceVideodec2QueryDecoderMemoryInfo",
                                             kQueryDecoderMemoryInfo, reachable, error, &config,
                                             &memory))
    {
        close();
        return false;
    }
    sys::log("[YTV] videodec2 memory: cpu=%zu gpu=%zu shared=%zu frame=%zu align=%u",
             static_cast<std::size_t>(memory.cpu_memory_size),
             static_cast<std::size_t>(memory.gpu_memory_size),
             static_cast<std::size_t>(memory.cpu_gpu_memory_size),
             static_cast<std::size_t>(memory.max_frame_buffer_size),
             static_cast<unsigned>(memory.frame_buffer_alignment));

    // 4. Map each returned region the verified way: the CPU workspace is named
    //    flexible memory, the GPU and shared regions are separate direct-memory
    //    allocations (type 12) with their own protections.
    const std::size_t cpu_bytes =
        align_up(static_cast<std::size_t>(memory.cpu_memory_size), kDirectAlignment);
    if (cpu_bytes != 0)
    {
        memory.cpu_memory = prepare_cpu_workspace(cpu_bytes, reachable, error);
        if (!memory.cpu_memory)
        {
            close();
            return false;
        }
    }

    const std::size_t gpu_bytes =
        align_up(static_cast<std::size_t>(memory.gpu_memory_size), kDirectAlignment);
    if (gpu_bytes != 0 &&
        !alloc_direct("gpu", gpu_bytes, kProtectionGpu, limit, &session.gpu_physical,
                      &session.gpu_mapping, reachable, error))
    {
        close();
        return false;
    }
    session.gpu_bytes = gpu_bytes;
    memory.gpu_memory = session.gpu_mapping;
    memory.gpu_memory_size = gpu_bytes;
    if (session.gpu_mapping != nullptr)
        std::memset(session.gpu_mapping, 0, session.gpu_bytes);

    const std::size_t cpu_gpu_bytes =
        align_up(static_cast<std::size_t>(memory.cpu_gpu_memory_size), kDirectAlignment);
    if (cpu_gpu_bytes != 0)
    {
        if (!alloc_direct("cpu_gpu", cpu_gpu_bytes, kProtectionCpuGpu, limit,
                          &session.cpu_gpu_physical, &session.cpu_gpu_mapping, reachable, error))
        {
            close();
            return false;
        }
        session.cpu_gpu_bytes = cpu_gpu_bytes;
        memory.cpu_gpu_memory = session.cpu_gpu_mapping;
        memory.cpu_gpu_memory_size = cpu_gpu_bytes;
        std::memset(session.cpu_gpu_mapping, 0, session.cpu_gpu_bytes);
    }

    // A slot can be accepted even when no picture is returned. Keep it
    // reserved until the decoder returns that surface or the session is reset.
    const std::size_t frame_alignment =
        std::max<std::size_t>(memory.frame_buffer_alignment, kDirectAlignment);
    if (memory.max_frame_buffer_size == 0 || frame_alignment > (1u << 20) ||
        (frame_alignment & (frame_alignment - 1)) != 0 ||
        memory.max_frame_buffer_size > (64u << 20))
    {
        set_error(error, "sceVideodec2QueryDecoderMemoryInfo: invalid frame buffer requirements");
        close();
        return false;
    }
    session.frame_slots = high_res ? 10 : kMaxFrameSlots;
    session.frame_slot_bytes = align_up(memory.max_frame_buffer_size, frame_alignment);
    // swscale may read past the end of the last plane for SIMD loads.
    const std::size_t frame_bytes =
        session.frame_slot_bytes * session.frame_slots + kDirectAlignment;
    if (!alloc_direct("frame", frame_bytes, kProtectionCpuGpu, limit, &session.frame_physical,
                      &session.frame_pool, reachable, error, frame_alignment))
    {
        close();
        return false;
    }
    session.frame_pool_bytes = frame_bytes;
    std::memset(session.frame_pool, 0x80, frame_bytes);

    // The decoder can still read compressed input after Decode returns, so
    // keep a ring of direct-memory access units separate from AVPacket storage.
    if (!alloc_direct("access units", kAccessUnitSlots * kAccessUnitBytes, kProtectionCpuGpu, limit,
                      &session.au_physical, &session.au_pool, reachable, error))
    {
        close();
        return false;
    }

    // 5. Create the decoder on that memory and put it in its initial state.
    void *decoder = nullptr;
    if (!call_step<CreateDecoderFn>("sceVideodec2CreateDecoder", kCreateDecoder, reachable, error,
                                    &config, &memory, &decoder))
    {
        close();
        return false;
    }
    session.decoder = decoder;
    if (!reset(error))
    {
        close();
        return false;
    }

#if PREVIEW_STRESS
    stress::decoder_opened();
#endif
    sys::log("[YTV] videodec2 open: ready slot=%zu compute=%zu (imports %d/%d)",
             session.frame_slot_bytes, session.compute_bytes, reachable, kVideodecImportCount);
    return true;
}

bool HardwareDecoder::ready() const
{
    return m_session != nullptr && m_session->decoder != nullptr;
}

bool HardwareDecoder::decode(const std::uint8_t *data, std::size_t size, std::int64_t pts,
                             DecodedPicture &out, std::string *error)
{
    if (!ready() || data == nullptr || size == 0 || size > kAccessUnitBytes - kAccessUnitPadding)
    {
        set_error(error, "videodec2: decoder unavailable or invalid access unit size");
        return false;
    }

    Session &session = *m_session;
    auto *au = static_cast<std::uint8_t *>(session.au_pool) + session.next_au * kAccessUnitBytes;
    std::memcpy(au, data, size);
    std::memset(au + size, 0, kAccessUnitPadding);
    session.next_au = (session.next_au + 1) % kAccessUnitSlots;

    InputData input{};
    input.this_size = sizeof(InputData);
    input.au_data = au;
    input.au_size = size;
    input.presentation_time = static_cast<std::uint64_t>(pts);
    input.decode_time = UINT64_MAX;
    return session.submit(&input, out, error);
}

bool HardwareDecoder::flush(DecodedPicture &out, std::string *error)
{
    return ready() && m_session->submit(nullptr, out, error);
}

bool HardwareDecoder::reset(std::string *error)
{
    if (!ready() || !call_step<ResetFn>("sceVideodec2Reset", kReset, m_session->reachable, error,
                                        m_session->decoder))
        return false;

    m_session->held.fill(false);
    m_session->next_au = 0;
    m_session->submitted = false;
    m_session->reported_picture = false;
    return true;
}

bool HardwareDecoder::Session::submit(const InputData *input, DecodedPicture &picture,
                                      std::string *error)
{
    picture = {};
    std::size_t slot = frame_slots;
    for (std::size_t index = 0; index < frame_slots; ++index)
    {
        if (!held[index] && !caller_held[index].load(std::memory_order_acquire))
        {
            slot = index;
            break;
        }
    }
    if (slot == frame_slots)
    {
        set_error(error, "videodec2: all output slots are held");
        return false;
    }

    auto *base = static_cast<std::uint8_t *>(frame_pool);
    FrameBuffer frame{};
    frame.this_size = sizeof(frame);
    frame.frame_buffer = base + slot * frame_slot_bytes;
    frame.frame_buffer_size = frame_slot_bytes;
    OutputInfo output{};
    output.this_size = sizeof(output);

    const char *name = input != nullptr ? "sceVideodec2Decode" : "sceVideodec2Flush";
    const auto decode = reinterpret_cast<DecodeFn>(kDecoderImports[kDecode]);
    const auto drain = reinterpret_cast<FlushFn>(kDecoderImports[kFlush]);
    if ((input != nullptr && decode == nullptr) || (input == nullptr && drain == nullptr))
    {
        set_error(error, unbound_error(reachable));
        return false;
    }
    const bool first = !submitted;
    if (first)
        sys::log("[YTV] videodec2 first %s", name);
    submitted = true;
    const int result = input != nullptr ? decode(decoder, input, &frame, &output)
                                        : drain(decoder, &frame, &output);
    if (first || result != 0)
        log_step(name, result, reachable);
    if (result != 0)
    {
        set_error(error, step_error(name, result));
        return false;
    }
    held[slot] = frame.accepted != 0;
    if (output.error)
    {
        set_error(error, std::string(name) + ": decoder reported a corrupt picture");
        return false;
    }
    if (!output.valid)
        return true;

    const auto offset = reinterpret_cast<std::uintptr_t>(output.frame_buffer) -
                        reinterpret_cast<std::uintptr_t>(base);
    if (offset % frame_slot_bytes != 0 || offset / frame_slot_bytes >= frame_slots ||
        (offset / frame_slot_bytes != slot && !held[offset / frame_slot_bytes]))
    {
        set_error(error, std::string(name) + ": picture outside the supplied output slots");
        return false;
    }

    // The UV plane starts after the decoder's coded luma rows, even when the
    // container crops 1088 to 1080. AVC is restricted to 8-bit 4:2:0 input.
    const std::size_t pitch = output.frame_pitch_in_bytes;
    const std::size_t rows = output.frame_height;
    if (output.frame_width < static_cast<unsigned>(width) || output.frame_width - width >= 32 ||
        rows < static_cast<std::size_t>(height) || rows - height >= 32 ||
        pitch < output.frame_width || pitch != output.frame_pitch || (pitch & 1) != 0 ||
        output.frame_buffer_size > frame_slot_bytes ||
        pitch > output.frame_buffer_size / (rows + (rows + 1) / 2))
    {
        sys::log(
            "[YTV] videodec2 unsupported output: %ux%u pitch=%u/%u format=%u count=%u bytes=%zu",
            output.frame_width, output.frame_height, output.frame_pitch,
            output.frame_pitch_in_bytes, output.frame_format, output.picture_count,
            static_cast<std::size_t>(output.frame_buffer_size));
        set_error(error, std::string(name) + ": invalid or unsupported NV12 picture");
        return false;
    }

    const std::size_t out_slot = offset / frame_slot_bytes;
    held[out_slot] = false;
    caller_held[out_slot].store(true, std::memory_order_release);
    picture = {base + offset, base + offset + pitch * rows, width,
               height,        static_cast<int>(pitch),      static_cast<int>(out_slot)};
    if (!reported_picture)
    {
        sys::log("[YTV] videodec2 NV12 picture %ux%u (visible %dx%d), pitch=%zu, format=%u",
                 output.frame_width, output.frame_height, width, height, pitch,
                 output.frame_format);
        reported_picture = true;
    }
    return true;
}

void HardwareDecoder::release_picture(int slot)
{
    if (m_session == nullptr || slot < 0 ||
        static_cast<std::size_t>(slot) >= m_session->frame_slots)
        return;
    m_session->caller_held[static_cast<std::size_t>(slot)].store(false, std::memory_order_release);
}

int HardwareDecoder::free_slots() const
{
    if (m_session == nullptr)
        return 0;
    int count = 0;
    for (std::size_t index = 0; index < m_session->frame_slots; ++index)
    {
        if (!m_session->held[index] &&
            !m_session->caller_held[index].load(std::memory_order_acquire))
            ++count;
    }
    return count;
}

int HardwareDecoder::held_by_caller() const
{
    if (m_session == nullptr)
        return 0;
    int count = 0;
    for (std::size_t index = 0; index < m_session->frame_slots; ++index)
    {
        if (m_session->caller_held[index].load(std::memory_order_acquire))
            ++count;
    }
    return count;
}

int HardwareDecoder::slot_count() const
{
    return m_session != nullptr ? static_cast<int>(m_session->frame_slots) : 0;
}

void HardwareDecoder::close()
{
    if (m_session == nullptr)
        return;

    Session &session = *m_session;
    std::string ignored;

    if (session.decoder != nullptr)
    {
        (void)call_step<DeleteDecoderFn>("sceVideodec2DeleteDecoder", kDeleteDecoder,
                                         session.reachable, &ignored, session.decoder);
        session.decoder = nullptr;
    }

    const auto release_direct =
        [](const char *region, void *mapping, std::int64_t physical, std::size_t bytes)
    {
        if (mapping != nullptr)
        {
            unmap_region(region, mapping, bytes);
            release_physical(region, physical, bytes);
        }
    };

    release_direct("access units", session.au_pool, session.au_physical,
                   kAccessUnitSlots * kAccessUnitBytes);
    release_direct("frame", session.frame_pool, session.frame_physical, session.frame_pool_bytes);
    release_direct("cpu_gpu", session.cpu_gpu_mapping, session.cpu_gpu_physical,
                   session.cpu_gpu_bytes);
    release_direct("gpu", session.gpu_mapping, session.gpu_physical, session.gpu_bytes);
    if (session.compute_queue != nullptr)
    {
        (void)call_step<ReleaseComputeQueueFn>("sceVideodec2ReleaseComputeQueue",
                                               kReleaseComputeQueue, session.reachable, &ignored,
                                               session.compute_queue);
        session.compute_queue = nullptr;
    }
    release_direct("compute", session.compute_mapping, session.compute_physical,
                   session.compute_bytes);

    m_session.reset();
    workspace.release();
}

} // namespace hui::ps5
