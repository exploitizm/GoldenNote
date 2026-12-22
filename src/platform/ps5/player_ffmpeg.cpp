// youtube-tv - Console player: PacBrew ffmpeg 7.x demux, decode and resample.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The console build links static libavformat/libavcodec/libavutil/libswscale/
// libswresample built with OpenSSL, so the signed googlevideo.com URLs open
// directly over https. Video and audio each get their own AVFormatContext (the
// DASH streams are separate URLs); there is no synchronising container.
//
// Demux and decode run on one worker thread the player starts at the first
// update(): it reads packets, decodes them (Videodec2 or ffmpeg), feeds the
// AudioSink and fills a bounded picture queue. The frame thread only advances
// the clock and, in poll_frame(), presents the picture the audio clock has
// reached (holding while the queue is ahead, dropping pictures the clock has
// passed). A slow read or decode therefore never costs a display frame, and
// the decoder can run ahead of the screen. If the thread cannot be created,
// update() does the same work in a bounded slice per frame as before.
//
// Locking: decode_mutex_ covers the demuxers, decoders and audio path; the
// worker holds it for one pass at a time and seek() takes it after asking the
// worker to yield. The video demuxer has one reader at a time: the read-ahead
// thread once it was started (always before the worker), else whoever holds
// decode_mutex_; demux_mutex_ keeps a seek and the reader apart. mutex_ covers the picture queue,
// the RGBA pool and the presentation state, and is only ever held briefly.
//
// Hardware pictures are packed into the picture pool on the decode thread
// (see emit_hardware_picture for why they are not queued in place).
//
// Playback speed: the audio goes through libavfilter's atempo (pitch kept)
// after the resampler, and the clock maps the sink's output frames back to
// media time through yt::SegmentClock (yt/playback_rate.hpp). At 1.0 there is
// no filter at all. Video needs nothing but the clock: presentation follows
// it, and above 1.0 the pictures the screen has no frame for are skipped.
//
// Every stage logs one "ffmpeg: ..." line so yt.log shows which step failed or
// is too slow, and open() failures are readable through error().

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "yt/log.hpp"
#include "yt/playback_rate.hpp"
#include "yt/player.hpp"
#include "yt/codec.hpp"

// Console-only: the Videodec2 hardware path and its reachability probe live
// under src/platform/ps5/, which the host builds do not compile.
#include "platform/ps5/curl_avio.hpp"
#include "platform/ps5/videodec.hpp"
#if PREVIEW_STRESS
#include "platform/ps5/preview_stress.hpp"
#endif

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/mathematics.h>
#include <libavutil/pixfmt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

    // The filters the tempo graph uses. libavfilter's own registry (allfilters.o)
    // lists every filter ffmpeg was built with, and linking it drags in libass,
    // fontconfig, freetype and postproc for filters this app never runs. The two
    // lookups below replace it: avfiltergraph.o resolves avfilter_get_by_name
    // here (it inserts aresample/aformat by name when formats need converting),
    // and the archive's allfilters.o is never pulled into the link.
    extern const AVFilter ff_asrc_abuffer;
    extern const AVFilter ff_asink_abuffer;
    extern const AVFilter ff_af_atempo;
    extern const AVFilter ff_af_aformat;
    extern const AVFilter ff_af_aresample;
    extern const AVFilter ff_af_anull;

    namespace
    {
    const AVFilter *const kTempoFilters[] = {&ff_asrc_abuffer, &ff_asink_abuffer, &ff_af_atempo,
                                             &ff_af_aformat,   &ff_af_aresample,  &ff_af_anull};
    } // namespace

    const AVFilter *av_filter_iterate(void **opaque)
    {
        const std::uintptr_t index = reinterpret_cast<std::uintptr_t>(*opaque);
        if (index >= sizeof(kTempoFilters) / sizeof(kTempoFilters[0]))
            return nullptr;
        *opaque = reinterpret_cast<void *>(index + 1);
        return kTempoFilters[index];
    }

    const AVFilter *avfilter_get_by_name(const char *name)
    {
        if (name == nullptr)
            return nullptr;
        for (const AVFilter *filter : kTempoFilters)
        {
            if (std::strcmp(filter->name, name) == 0)
                return filter;
        }
        return nullptr;
    }
}

#include <dav1d/dav1d.h>
#include <pthread.h>

// dav1d's runtime CPU feature flags (src/cpu.c), set at its first dav1d_open:
// SSE2 1, SSSE3 2, SSE4.1 4, AVX2 8. 0 means it runs its plain C code.
extern "C" unsigned dav1d_cpu_flags;

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>

namespace yt
{

namespace
{

// Output format of the audio path: 48 kHz stereo float, the sink's contract.
constexpr int kOutputRate = 48000;
constexpr int kDecoderThreads = 4;
constexpr int kVideoPacketsPerUpdate = 4;
constexpr std::size_t kHardwareTimestampLimit = 32;
constexpr int kAudioPacketsPerUpdate = 8;
// Stop feeding the sink once it holds half a second; keeps latency low.
constexpr int kAudioCushionFrames = kOutputRate / 2;
// A decoder that will not write must not grow the carry buffer without end.
constexpr std::size_t kMaxCarryFrames = kOutputRate;
// open() must never pin the worker on a dead host, and update() must never pin
// the frame thread on a stalled read: the network interrupt fires once the
// matching deadline passes. Microseconds.
constexpr std::int64_t kOpenTimeoutUs = 20'000'000;
constexpr std::int64_t kUpdateBudgetUs = 8'000;
// The worker's pass length. It is not tied to a display frame; it only bounds
// how long seek() and close() wait for the worker to yield, and the network
// interrupt still adds kInterruptGraceUs before cutting a live transfer.
constexpr std::int64_t kWorkerSliceUs = 20'000;
// How long the worker sleeps after a pass that made no progress (the queue is
// full, the audio cushion is full, playback is paused or the streams ended).
constexpr int kWorkerIdleUs = 2'000;
// ffmpeg decodes on this thread (its own frame threads do the bulk), and
// sws_scale converts here, so it gets more stack than the service workers.
constexpr std::size_t kWorkerStack = 2u * 1024u * 1024u;
// The video read-ahead: a reader thread downloads compressed packets this far
// ahead of the decoder, so a pause in the download (4K60 VP9 is ~25 Mbit/s)
// costs no decoded frames. Bytes bound it (about 8 s of 4K, minutes of 1080p);
// the packet count bounds a stream of tiny packets.
constexpr std::size_t kReadAheadBytes = 24u * 1024u * 1024u;
constexpr std::size_t kReadAheadPackets = 4096;
// The reader's sleep while the read-ahead is full or held.
constexpr int kReaderIdleUs = 2'000;
// Read failures in a row before the reader reports the stream dead.
constexpr int kReaderMaxErrors = 3;
// Below this many queued pictures video is pumped before audio, so a decoder
// that fell behind catches up instead of waiting for the audio cushion.
constexpr std::size_t kVideoStarvedDepth = 2;
// Output slots left to Videodec2 for reference and reorder pictures: the queue
// of hardware pictures never holds more than slot_count() minus these.
constexpr int kHardwareDecoderSlots = 4;
// The update budget only stops a read that is producing nothing. A transfer
// that is making progress (a large keyframe packet from a slow host) must be
// allowed to finish, so the interrupt ignores the update deadline until it is
// exceeded by this margin: a healthy read finishes in a few milliseconds, and
// even a stalled one is cut here instead of freezing the frame thread for
// ffmpeg's full rw_timeout (kNetworkTimeout). A read cut this way is retried,
// but a stream whose reads are only ever cut is not slow, it is dead, and ends
// after kMaxStallReads of them.
constexpr std::int64_t kInterruptGraceUs = 1'000'000;
// Consecutive read/decode failures a stream survives before it is declared
// dead. A single EAGAIN, timeout or interrupted read never ends playback.
constexpr int kMaxConsecutiveErrors = 3;
// Interrupt/budget-cut reads a stream survives without producing a single
// packet before it is declared dead. Each one costs kInterruptGraceUs (the
// read blocks until the grace has passed) and the pumps count them, not
// kMaxConsecutiveErrors, because such a read is classified as retryable: a
// dead host would otherwise hold the frame thread at ~1 fps forever.
constexpr int kMaxStallReads = 4;
// AV1 decodes in libdav1d (the console has no AV1 hardware path, and
// libavcodec's own `av1` decoder is a hardware-only wrapper that crashes on the
// first frame without one). dav1d's frame threads: most of the 8 cores, the
// rest left to the frame, audio, network and decode threads.
constexpr int kDav1dThreads = 6;
// Frames dav1d decodes in parallel: 1, no frame threading. With 2 (frame
// threading) dav1d deadlocked on the console 2 s into an AV1 Short
// (9edizyiVcuE, 608x1080, show_existing_frame every other packet): a frame
// never finished and dav1d_get_picture waited on it forever. The same packets
// (dumped on the console) decode with frame threading on a PC, also replayed
// through this file's own feed logic and pinned to 1-4 cores, so the fault is
// in how dav1d's frame threads run on the PS5, not in the stream. Console
// runs: 1 thread 1.4-2 ms/frame, 6 threads + delay 1 0.9 ms/frame, both at
// full rate with no stall. The tile and post-filter threads stay.
constexpr int kDav1dFrameDelay = 1;
// feed_av1 gives up when dav1d neither takes data nor hands out a picture
// this many times in a row (it waits for a frame on each of them).
constexpr int kAv1NoProgressLimit = 64;
// Decode errors recover_av1 absorbs before the video is ended instead.
constexpr int kAv1MaxRecoveries = 5;
constexpr std::int64_t kAv1RecoveryWindowUs = 10'000'000;
// A decode pass running longer than this is logged with the call it is in.
constexpr std::int64_t kStallWarnUs = 5'000'000;
// The fault-injection switch for testing AV1 recovery on the console, and the
// packet it damages (about 5 s into a 24-30 fps stream).
constexpr const char *kAv1FaultFlag = "/app0/fault_av1";
constexpr int kAv1FaultPacket = 150;
// Diagnosis switches: /app0/dump_av1 writes the first kAv1DumpPackets AV1
// packets as an IVF file dav1d's own CLI decodes on a PC; /app0/dav1d_threads
// (a number) overrides kDav1dThreads, with the frame delay following it.
constexpr const char *kAv1DumpFlag = "/app0/dump_av1";
constexpr const char *kAv1DumpPath = "/download0/hui/dev/av1_dump.ivf";
constexpr int kAv1DumpPackets = 900;
constexpr const char *kDav1dThreadsFlag = "/app0/dav1d_threads";
// dav1d refuses pictures larger than this (pixels) with an error instead of
// allocating them: 2560x1440. Selection keeps AV1 at 1080p; this is the net.
constexpr unsigned kDav1dFrameSizeLimit = 2560u * 1440u;
// Software AV1 on this CPU is far slower than real time, so a handful of
// packets proves nothing: during open() the decoder gets this many access units
// and this long before "no frames" is a verdict. The console has no AV1
// hardware path, so software is the only one there is.
constexpr int kAv1ProbeFrames = 24;
constexpr std::int64_t kAv1ProbeWindowUs = 2'000'000;
// Decoded pictures waiting for their presentation time. The queue bounds how
// far ahead of the clock the decoder may run (12 frames is ~0.4 s at 30 fps);
// when it is full the decoder holds, when it is empty the picture holds.
constexpr std::size_t kVideoQueueDepth = 12;
// Leave heap space for the decoder, network responses and UI. At 1080p this
// budget allows four queued RGBA pictures plus the display/conversion slots.
// Larger pictures retain a minimum queue of one (three live slots total).
constexpr std::size_t kVideoPoolBudgetBytes = 48u * 1024u * 1024u;
constexpr std::size_t kVideoPoolHeadroom = 2;
constexpr std::size_t kVideoMinQueueDepth = 1;
// The pool table itself is fixed: the queue never exceeds kVideoQueueDepth
// pictures and only the picture on screen and the one being converted live
// outside it, so kVideoQueueDepth + kVideoPoolHeadroom slots always suffice.
constexpr std::size_t kVideoPoolSlots = kVideoQueueDepth + kVideoPoolHeadroom;
// A video frame this far behind the audio clock is stale: converting and
// queueing it cannot catch up, so it is dropped.
constexpr double kLateFrameToleranceS = 0.10;
// Drift between the presented picture and the audio clock worth a log line.
constexpr double kDriftLogS = 0.20;
// How many stale frames in a row may be dropped before the picture is advanced
// again. A decoder that is simply slower than real time (software VP9/AV1 on
// this CPU) would otherwise settle on one still picture; the cap keeps the
// video moving and the "decode slow" line explains the stutter.
constexpr int kMaxLateDropRun = 10;
// Sentinel "nothing has been handed out / no pts" value.
constexpr double kNoPts = -1.0e18;
// Preallocated fatal message published by the reader/worker if a mid-stream
// reconnect or seek encounters an untrusted TLS certificate.
const std::string kVideoTlsError = "tls: certificate verification failed";

std::int64_t now_us()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string av_error(int code)
{
    char buffer[AV_ERROR_MAX_STRING_SIZE] = {};
    if (av_strerror(code, buffer, sizeof(buffer)) < 0)
    {
        return "error " + std::to_string(code);
    }
    return std::string(buffer);
}

const char *video_codec_label(AVCodecID id)
{
    switch (id)
    {
    case AV_CODEC_ID_AV1:
        return "AV1";
    case AV_CODEC_ID_VP9:
        return "VP9";
    case AV_CODEC_ID_H264:
        return "AVC";
    default:
        return "?";
    }
}

// The player only ever sees AV codec ids; the hardware path and
// videodec_supports() speak yt::Codec.
Codec codec_from_av_id(AVCodecID id)
{
    switch (id)
    {
    case AV_CODEC_ID_H264:
        return Codec::avc;
    case AV_CODEC_ID_VP9:
        return Codec::vp9;
    case AV_CODEC_ID_AV1:
        return Codec::av1;
    default:
        return Codec::unknown;
    }
}

// VP9 uncompressed header (spec 6.2), just far enough to answer whether a coded
// frame is shown. A hidden frame (show_frame = 0: an alt-ref) is decoded for
// reference only, so it must not be paired with a timestamp or presented;
// show_existing_frame is shown (Videodec2 writes the referenced picture into
// the offered slot). Anything that does not parse counts as shown. Same rule
// as EVO-PLAYER-PS5's vp9_frame_is_shown, which plays VP9 on Videodec2.
bool vp9_frame_is_shown(const std::uint8_t *data, std::size_t size)
{
    std::size_t bit = 0;
    const auto read = [&]() -> int
    {
        const std::size_t at = bit++;
        return (at >> 3) < size ? (data[at >> 3] >> (7 - (at & 7))) & 1 : 0;
    };
    if (read() != 1 || read() != 0) // frame_marker 0b10
        return true;
    const int profile = read() | (read() << 1);
    if (profile == 3)
        (void)read(); // reserved_zero
    if (read() != 0)  // show_existing_frame
        return true;
    (void)read();       // frame_type
    return read() != 0; // show_frame
}

// One demuxer/decoder pair. Video and audio each own one of these.
struct Demuxer
{
    std::unique_ptr<CurlAvio> avio;
    AVFormatContext *format = nullptr;
    AVCodecContext *codec = nullptr;
    AVStream *stream = nullptr;
    int stream_index = -1;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    bool eof = false;     // av_read_frame reported the end
    bool drained = false; // the decoder has emitted everything it will
    // Consecutive read/decode failures; only repeated hard failures end the
    // stream, and the first one is logged with its exact av_strerror text.
    int consecutive_errors = 0;
    // Consecutive interrupt/budget-cut reads that produced no packet; any read
    // that returns data clears it. kMaxStallReads in a row are a dead stream,
    // not a slow one (see note_stalled_read).
    int stalled_reads = 0;
    std::chrono::steady_clock::time_point last_error_log{};
};

// The interrupt callback cuts a blocking read when the open deadline, the
// update budget or close() says so; ffmpeg reports that as AVERROR_EXIT. That
// is not a stream error: the packet is read again on the next update().
bool is_interrupt_error(int code)
{
    return code == AVERROR_EXIT;
}

// One read/decode failure. Logs the exact av_strerror text with its code (the
// first failure at once, then at most one line per second) and answers whether
// the stream may still be retried: kMaxConsecutiveErrors in a row end it.
bool note_stream_error(Demuxer &demuxer, const char *stream, const char *what, int code)
{
    if (demuxer.avio && demuxer.avio->tls_failed())
    {
        log::line("ffmpeg: %s %s aborted: %s", stream, what, demuxer.avio->last_error().c_str());
        return false;
    }
    ++demuxer.consecutive_errors;
    const auto now = std::chrono::steady_clock::now();
    if (demuxer.consecutive_errors == 1 || now - demuxer.last_error_log >= std::chrono::seconds(1))
    {
        demuxer.last_error_log = now;
        log::line("ffmpeg: %s %s failed: %s (%d), failure %d/%d", stream, what,
                  av_error(code).c_str(), code, demuxer.consecutive_errors, kMaxConsecutiveErrors);
    }
    return demuxer.consecutive_errors < kMaxConsecutiveErrors;
}

// One read the update budget or the interrupt cut before it produced a packet.
// Such a read is normally retried silently, but when it keeps happening the
// host is dead rather than slow: answers whether the stream may be retried,
// false once kMaxStallReads in a row were cut (roughly one second apart).
bool note_stalled_read(Demuxer &demuxer)
{
    return ++demuxer.stalled_reads < kMaxStallReads;
}

class FfmpegPlayer final : public Player
{
  public:
    FfmpegPlayer() = default;
    FfmpegPlayer(const FfmpegPlayer &) = delete;
    FfmpegPlayer &operator=(const FfmpegPlayer &) = delete;
    ~FfmpegPlayer() override
    {
        release();
    }

    bool open(const std::string &video_url, const std::string &audio_url, AudioSink *sink) override;
    void close() override;
    void set_decode_mode(DecodeMode mode) override
    {
        // Read by the next open(); changing it mid-playback does nothing until
        // open() is called again.
        decode_mode_ = mode;
    }

    bool running() const override
    {
        return running_;
    }
    double duration_s() const override;
    std::string quality_label() const override
    {
        return quality_;
    }

    void update() override;
    VideoFrameView poll_frame() override;

    double clock_s() const override
    {
        return clock_.load();
    }
    void seek(double seconds) override;
    void set_paused(bool paused) override;
    bool paused() const override
    {
        return paused_.load();
    }
    void set_playback_rate(double rate) override;
    double playback_rate() const override
    {
        return rate_.load();
    }
    double buffered_s() const override;
    bool ended() const override
    {
        return fatal_.load() || ended_;
    }
    const std::string &error() const override
    {
        if (const auto *failure = fatal_.load())
            return *failure;
        return error_;
    }

  private:
    struct QueuedPicture;

    static int interrupt_cb(void *opaque);
    static void *worker_entry(void *opaque);
    static void *reader_entry(void *opaque);

    // The video read-ahead (see kReadAheadBytes). Started with the worker;
    // while it runs, only it reads video_.format, and read_video_packet()
    // hands its packets to the pump.
    void start_reader();
    void stop_reader();
    void reader_loop();
    // The next video packet: from the read-ahead when the reader runs (EAGAIN
    // while it is empty but the stream goes on), else av_read_frame directly.
    int read_video_packet(AVPacket *packet);
    // Holds the reader out of video_.format (its current read is cut) and
    // empties the read-ahead, for a seek on the video demuxer; resume_reader()
    // lets it read again from the new position.
    void hold_reader();
    void resume_reader();
    void clear_read_ahead();
    // Once every 2 s: download rate and read-ahead depth, decode and copy
    // time per hardware picture.
    void note_pipeline_stats();

    // The decode worker: started by the first update(), stopped by release().
    void start_worker();
    void stop_worker();
    void worker_loop();
    // One pump pass (audio and video) under decode_mutex_, bounded by
    // budget_us. Returns whether it read, decoded or emitted anything.
    bool run_pass(std::int64_t budget_us, bool log_budget);
    // True while close() or seek() wants the worker out of its current call.
    bool cancelled() const
    {
        return abort_.load() || preempt_.load();
    }
    // Queue checks for the pump (take mutex_).
    bool video_queue_full();
    std::size_t video_queue_size();
    // Gives a picture's storage back (pool slot or decoder slot). mutex_ held.
    void release_picture(QueuedPicture &picture);
    // A geometry change drops what is queued and resizes the queue. mutex_ held.
    void note_geometry(int width, int height, std::size_t bytes, bool hardware);
    // Drops every picture that lives in a retired hardware decoder's slots, so
    // the decoder can be destroyed. Frame thread, mutex_ held.
    void purge_retired_pictures();
    double pts_seconds(std::int64_t timestamp) const;

    bool open_demuxer(Demuxer &demuxer, const std::string &url, bool video);
    bool init_audio_resampler();
    std::string make_quality_label() const;

    void pump_video(int budget);
    void pump_audio(int budget);
    bool emit_video(AVFrame *frame);
    bool drop_late_video(double pts);
    void open_hardware_decoder();
    // AV1 through libdav1d (see kDav1dThreads). The packets bypass libavcodec.
    bool open_av1_decoder();
    // Hands one packet to dav1d (see feed_av1).
    bool decode_av1_packet(const AVPacket *packet, std::string &reason);
    // Sends what is left of av1_data_ and takes pictures out while the
    // picture queue has room. With frame threads one packet can finish two
    // pictures, so a full queue parks the rest (dav1d keeps its pictures, the
    // unsent bytes stay in av1_data_) instead of dropping the picture that is
    // due next. Returns false on a decoder error.
    bool feed_av1(std::string &reason);
    // Takes pictures out while the queue has room; drain = the stream ended,
    // so an empty decoder means the video is done. wait = dav1d refused more
    // data (send gave EAGAIN): a second dav1d_get_picture without a send in
    // between waits for the oldest frame in flight and reports its error,
    // which a bare send/get loop never sees (it spun forever on a corrupt
    // frame). *taken counts the pictures that came out.
    bool receive_av1_pictures(bool drain, std::string &reason, bool wait = false,
                              int *taken = nullptr);
    // After a decode error mid-stream: flush dav1d and resume at the next
    // keyframe, so a damaged packet (a dropped connection's reconnect) costs a
    // moment of picture rather than the video. False when it keeps failing.
    bool recover_av1(const std::string &reason);
    // Names the call the decode thread is in, for the stall watchdog.
    void set_stage(const char *stage)
    {
        pass_stage_.store(stage, std::memory_order_relaxed);
    }
    void close_av1_decoder();
    void fall_back_to_software(const std::string &reason);
    bool rewind_software_video();
    bool decode_hardware_packet(const AVPacket *packet, std::string &reason);
    // One filtered unit (an Annex-B AVC access unit, or one VP9 frame of a
    // split superframe) into Videodec2.
    bool decode_hardware_unit(std::string &reason);
    bool emit_hardware_picture(const hui::ps5::DecodedPicture &picture, std::string &reason);
    void drain_hardware_video();
    void emit_audio(AVFrame *frame);
    double frame_pts(const AVFrame *frame) const;

    // Presentation gate driven by the audio clock (the wall clock when there is
    // no audio): drops queued pictures the clock has passed, presents the one
    // that is due and holds otherwise. Returns true when a new picture went on
    // screen during this call.
    bool present_due_picture();
    // RGBA buffers are reused through a pool, never reallocated per frame.
    // Both take mutex_ held.
    int acquire_video_buffer(std::size_t size);
    void release_video_buffer(int index);
    // Logs "a/v drift" at most once a second when the presented picture and the
    // audio clock are more than kDriftLogS apart.
    void note_drift();

    void push_audio(const float *stereo, std::size_t frames);
    // The atempo graph for `rate` (48 kHz stereo float in and out); false and
    // no graph when it cannot be built. decode_mutex_ held.
    bool build_tempo(double rate);
    void free_tempo();
    // Resampled audio into the graph; what comes out goes to push_audio.
    void tempo_feed(const float *stereo, std::size_t frames);
    // Ends the graph's input and pushes what it still holds (a speed change or
    // the end of the audio: the samples belong to the old rate).
    void tempo_flush();
    void tempo_drain();
    // Applies `rate` with decode_mutex_ held: the old graph's tail goes to the
    // sink at the old rate, the clock gets a segment boundary, and the new
    // graph takes the audio from there.
    void apply_rate(double rate);
    // Played output frames, never smaller than the last value since a reset.
    std::uint64_t played_frames();
    bool flush_carry();
    void update_clock();

    // Decodes up to `packets` of the video stream (or `window_us` of wall time)
    // during open() to prove the decoder really produces pictures; stops at the
    // first frame it emits.
    void probe_video_frames(int packets, std::int64_t window_us);
    // Frame interval of the video stream in microseconds, 33 ms when unknown.
    std::int64_t frame_interval_us() const;
    // Logs "decode slow" at most once a second while the decoder cannot keep
    // up with the stream's frame interval.
    void note_decode_slow(std::int64_t spent_us);
    // Logs how many late frames were dropped, at most once a second.
    void note_video_drop();
    // A silent audio path must name its reason in yt.log: the first line at
    // once, then at most one per second, and only when the reason changes.
    void note_audio_silence(const char *reason);
    // The buffer pool's transitions are logged the first time and then at most
    // once a second each: yt.log's last lines must name the pool step a crash
    // happened in without logging every frame.
    void note_buffer_acquire(int index, std::size_t size);
    void note_buffer_release(int index, std::size_t size);
    // Frees every pool slot and forgets the free list.
    void clear_video_pool();

    void release_demuxer(Demuxer &demuxer);
    void release();

    // True once the current update() budget has passed (the network interrupt
    // stops a blocking read and the pumps bail instead of mistaking it for EOF).
    bool out_of_time() const;

    std::atomic<bool> abort_{false};
    // seek() sets it to cut the worker's current read and get decode_mutex_.
    std::atomic<bool> preempt_{false};
    std::mutex decode_mutex_;
    mutable std::mutex mutex_;
    pthread_t worker_{};
    bool worker_started_ = false;
    bool worker_failed_ = false;
    std::atomic<bool> worker_stop_{false};
    // Published by the worker after each pass; read by update().
    std::atomic<bool> video_drained_flag_{false};
    std::atomic<bool> audio_drained_flag_{false};
    // Bumped by the pumps whenever a packet is read or a frame is produced.
    std::uint64_t progress_ = 0;

    // Video read-ahead. demux_mutex_ is held by the reader around each read
    // and by whoever seeks video_.format (lock order: decode_mutex_, then
    // demux_mutex_). packets_mutex_ guards the queue and its counters.
    pthread_t reader_{};
    bool reader_started_ = false;
    std::atomic<bool> reader_stop_{false};
    std::atomic<bool> reader_hold_{false};
    // The reader's own thread id, for the interrupt callback: its reads are
    // cut only by close() and hold_reader(), never by the worker's budget.
    pthread_t reader_thread_{};
    std::atomic<bool> reader_thread_known_{false};
    std::mutex demux_mutex_;
    std::mutex packets_mutex_;
    std::deque<AVPacket *> packets_;
    std::size_t packets_bytes_ = 0;
    // 0 while the stream goes on; AVERROR_EOF or the failing read's code once
    // the reader has stopped reading. Read by the pump when the queue is empty.
    int reader_status_ = 0;
    std::int64_t read_ahead_back_pts_ = AV_NOPTS_VALUE;
    std::int64_t read_ahead_front_pts_ = AV_NOPTS_VALUE;
    std::uint64_t reader_bytes_ = 0;
    // Hardware timing for note_pipeline_stats (decode thread only).
    std::int64_t stats_start_us_ = 0;
    std::int64_t stats_decode_us_ = 0;
    std::int64_t stats_copy_us_ = 0;
    std::int64_t stats_decode_max_us_ = 0;
    int stats_frames_ = 0;
    std::uint64_t stats_reader_bytes_ = 0;
    // Steady-clock microseconds the network interrupt consults; 0 = no limit.
    // open_deadline_us_ covers the whole open() sequence, update_deadline_us_
    // the single update() call so the frame thread always gets the frame back.
    std::atomic<std::int64_t> open_deadline_us_{0};
    std::atomic<std::int64_t> update_deadline_us_{0};
    std::chrono::steady_clock::time_point last_budget_log_{};
    Demuxer video_;
    Demuxer audio_;
    AudioSink *sink_ = nullptr;

    bool running_ = false;
    std::atomic<bool> paused_{false};
    bool ended_ = false;
    std::atomic<bool> audio_active_{false};
    // The reader and decoder can publish a preallocated message without
    // allocating or mutating a string while the frame thread reads it.
    std::atomic<const std::string *> fatal_{nullptr};
    bool out_of_memory(int result)
    {
        if (result != AVERROR(ENOMEM))
            return false;
        fatal_.store(&kVideoMemoryError);
        return true;
    }
    std::string error_;
    std::string quality_;

    SwsContext *sws_ = nullptr;
    SwrContext *swr_ = nullptr;

    // Decoded pictures waiting for their presentation time. The RGBA buffers
    // live in a pool (a 1080p frame is ~8 MiB, so they are reused, never
    // reallocated per frame) and the queue pairs a buffer with its pts; the
    // presentation gate scans it against the clock. exposed_ is the picture
    // currently on screen, valid until the next picture is presented.
    // Hardware pictures skip the pool and stay in their decoder slot.
    //
    // The whole frame path is allocation-safe in this -fno-exceptions build:
    // the slot table and the queue are fixed-size and the picture bytes come
    // from nothrow new, so a heap that cannot produce a width*height*4 slot
    // ends playback cleanly instead of calling std::terminate.
    struct QueuedPicture
    {
        // Software pictures live in an RGBA (or NV12) pool slot...
        int buffer = -1;
        // ...hardware pictures in a Videodec2 output slot of `decoder`.
        hui::ps5::HardwareDecoder *decoder = nullptr;
        int slot = -1;
        const std::uint8_t *y = nullptr;
        const std::uint8_t *uv = nullptr;
        int pitch = 0;
        int width = 0;
        int height = 0;
        bool nv12 = false;
        bool bt709 = true;
        bool full_range = false;
        double pts = 0.0;
    };
    // Fixed-capacity FIFO of decoded pictures; never allocates.
    struct PictureQueue
    {
        std::array<QueuedPicture, kVideoQueueDepth> slots{};
        std::size_t head = 0;
        std::size_t count = 0;

        bool empty() const
        {
            return count == 0;
        }
        std::size_t size() const
        {
            return count;
        }
        void clear()
        {
            head = 0;
            count = 0;
        }
        QueuedPicture &front()
        {
            return slots[head];
        }
        void pop()
        {
            head = (head + 1) % kVideoQueueDepth;
            --count;
        }
        bool push(const QueuedPicture &picture)
        {
            if (count >= kVideoQueueDepth)
            {
                return false;
            }
            slots[(head + count) % kVideoQueueDepth] = picture;
            ++count;
            return true;
        }
        // Keeps the pictures `keep` accepts, in order.
        template <typename Keep> void retain(Keep keep)
        {
            std::array<QueuedPicture, kVideoQueueDepth> kept{};
            std::size_t kept_count = 0;
            for (std::size_t index = 0; index < count; ++index)
            {
                const QueuedPicture &picture = slots[(head + index) % kVideoQueueDepth];
                if (keep(picture))
                    kept[kept_count++] = picture;
            }
            slots = kept;
            head = 0;
            count = kept_count;
        }
    };
    // One reusable RGBA picture; the bytes come from nothrow new.
    struct VideoBuffer
    {
        std::unique_ptr<std::uint8_t[]> bytes;
        std::size_t size = 0;
    };
    std::array<VideoBuffer, kVideoPoolSlots> video_buffers_{};
    std::size_t video_buffer_count_ = 0; // slots ever handed out
    std::array<int, kVideoPoolSlots> video_free_buffers_{};
    std::size_t video_free_count_ = 0;
    PictureQueue video_queue_;
    // Effective queue bound, recomputed from the pool budget when the
    // resolution is known (see emit_video); kVideoQueueDepth until then.
    std::size_t video_queue_depth_ = kVideoQueueDepth;
    // The picture on screen: its storage stays valid until the next one is
    // presented, which is what lets the renderer upload from it after
    // poll_frame() returns.
    QueuedPicture exposed_{};
    double exposed_pts_ = kNoPts;
    bool picture_presented_ = false;
    double last_video_pts_ = 0.0;
    int video_width_ = 0;
    int video_height_ = 0;
    std::size_t video_frame_bytes_ = 0;
    bool video_hardware_ = false;
    bool frame_seen_ = false;

    // Resampler output and the sink-overflow carry, both grown with nothrow
    // new for the same reason as the picture slots.
    std::unique_ptr<std::uint8_t[]> audio_scratch_;
    std::size_t audio_scratch_size_ = 0;
    std::unique_ptr<float[]> carry_;
    std::size_t carry_capacity_ = 0; // floats
    std::size_t carry_frames_ = 0;
    // Written by the worker, read by the frame thread's clock.
    std::atomic<std::uint64_t> audio_frames_written_{0};
    std::uint64_t audio_frames_decoded_ = 0;
    bool audio_first_write_logged_ = false;
    std::string audio_silence_reason_;
    std::chrono::steady_clock::time_point last_audio_log_{};

    double video_interval_s_ = 1.0 / 30.0;
    std::uint64_t video_frames_dropped_ = 0;
    int late_drop_run_ = 0;
    // The decode-slow and drop lines are throttled separately: they describe
    // different things and must be able to appear in the same second.
    std::chrono::steady_clock::time_point last_decode_log_{};
    std::chrono::steady_clock::time_point last_drop_log_{};
    std::chrono::steady_clock::time_point last_drift_log_{};
    std::chrono::steady_clock::time_point last_acquire_log_{};
    std::chrono::steady_clock::time_point last_release_log_{};

    // Software by default; set_decode_mode() overrides it before open(). The
    // session is created only when a mode other than software asked for it, so
    // software playback never constructs or touches the hardware decoder.
    DecodeMode decode_mode_ = DecodeMode::auto_detect;
    std::unique_ptr<hui::ps5::HardwareDecoder> hardware_;
    // The AV1 decoder (libdav1d) when the video stream is AV1.
    Dav1dContext *av1_ = nullptr;
    bool av1_picture_queued_ = false;
    // recover_av1's budget: kAv1MaxRecoveries inside kAv1RecoveryWindowUs.
    int av1_recoveries_ = 0;
    std::int64_t av1_recovery_window_start_us_ = 0;
    // Test switch (/app0/fault_av1): corrupt one AV1 packet a few seconds in.
    bool av1_fault_ = false;
    // Diagnosis switch (/app0/dump_av1): the stream as received, IVF.
    std::FILE *av1_dump_ = nullptr;
    int av1_dumped_ = 0;
    int av1_packets_ = 0;
    // Stall watchdog: when the current decode pass began (0 = no pass) and
    // the call it is in. update() names a pass running longer than
    // kStallWarnUs; nothing else reports a decode thread blocked in a call.
    std::atomic<std::int64_t> pass_started_us_{0};
    std::atomic<const char *> pass_stage_{"idle"};
    bool stall_logged_ = false;
    // Bytes of the current packet dav1d has not taken yet (sz 0: none).
    Dav1dData av1_data_{};
    std::chrono::steady_clock::time_point last_overflow_log_{};
    // The codec hardware_ decodes (AVC or VP9); picks the bitstream filter and
    // the hidden-frame rule.
    Codec hardware_codec_ = Codec::unknown;
    // A decoder the worker gave up on while pictures may still sit in its
    // slots; the frame thread purges those and destroys it in poll_frame().
    std::unique_ptr<hui::ps5::HardwareDecoder> retired_hardware_;
    AVBSFContext *annex_b_ = nullptr;
    AVPacket *hardware_packet_ = nullptr;
    std::array<std::int64_t, kHardwareTimestampLimit> hardware_pts_{};
    std::size_t hardware_pts_count_ = 0;
    std::int64_t hardware_start_pts_ = AV_NOPTS_VALUE;
    bool hardware_picture_queued_ = false;
    bool wait_for_video_keyframe_ = false;

    // Playback speed. rate_ is the speed in effect (kept across open() and
    // close(): the app sets it once per session); tempo_* is the atempo graph
    // that realises it, null at 1.0.
    std::atomic<double> rate_{1.0};
    AVFilterGraph *tempo_graph_ = nullptr;
    AVFilterContext *tempo_src_ = nullptr;
    AVFilterContext *tempo_sink_ = nullptr;
    AVFrame *tempo_frame_ = nullptr;
    std::int64_t tempo_pts_ = 0;
    // Output frames to media time (frame thread only; see playback_rate.hpp).
    SegmentClock segment_clock_{kOutputRate};
    std::uint64_t last_played_ = 0;
    std::uint64_t pictures_superseded_ = 0;
    std::chrono::steady_clock::time_point last_rate_log_{};

    // Written by the frame thread, read by the worker's late-frame check.
    std::atomic<double> clock_{0.0};
    bool wall_anchor_ = false;
    std::chrono::steady_clock::time_point wall_last_{};
};

// The old start order only goes wrong when both threads are quick to read, and
// measuring a stack delays them.
bool measure_stacks()
{
#if PREVIEW_STRESS
    return !hui::ps5::stress::switches().old_order;
#else
    return true;
#endif
}

int FfmpegPlayer::interrupt_cb(void *opaque)
{
    const FfmpegPlayer *player = static_cast<const FfmpegPlayer *>(opaque);
    if (player->reader_thread_known_.load() &&
        pthread_equal(pthread_self(), player->reader_thread_) != 0)
    {
        // The reader blocks on the network on purpose: only close() and a
        // seek (hold_reader) cut it, never a decode pass's budget.
        return player->abort_.load() || player->reader_hold_.load() ? 1 : 0;
    }
    if (player->cancelled())
    {
        return 1;
    }
    const std::int64_t now = now_us();
    const std::int64_t open_deadline = player->open_deadline_us_.load();
    if (open_deadline != 0 && now >= open_deadline)
    {
        return 1;
    }
    const std::int64_t update_deadline = player->update_deadline_us_.load();
    // The update budget keeps the frame thread responsive but must not cut a
    // read that is still transferring: it only fires once the deadline has been
    // exceeded by kInterruptGraceUs. out_of_time() alone paces the pumps.
    if (update_deadline != 0 && now >= update_deadline + kInterruptGraceUs)
    {
        return 1;
    }
    return 0;
}

bool FfmpegPlayer::out_of_time() const
{
    const std::int64_t deadline = update_deadline_us_.load();
    return deadline != 0 && now_us() >= deadline;
}

bool FfmpegPlayer::open(const std::string &video_url, const std::string &audio_url, AudioSink *sink)
{
    release();
    fatal_.store(nullptr);
    error_.clear();
    sink_ = sink;

    if (video_url.empty())
    {
        error_ = "open: no video url";
        sink_ = nullptr;
        return false;
    }

    // Hard wall-clock limit for the whole open sequence: a dead host cannot
    // pin the worker thread, the interrupt stops the network call instead.
    open_deadline_us_.store(now_us() + kOpenTimeoutUs);
    const auto fail = [this](std::string message) -> bool
    {
        if (now_us() >= open_deadline_us_.load())
        {
            log::line("ffmpeg: open deadline reached");
            message = "open timed out";
        }
        release();
        error_ = std::move(message);
        return false;
    };

    if (!open_demuxer(video_, video_url, true))
        return fail(error_);
    quality_ = make_quality_label();

    open_hardware_decoder();
    if (!hardware_ && video_.stream->codecpar->height > kSoftwareMaxHeight)
        return fail(kSoftwareLimitError);

    if (video_.stream->codecpar->codec_id == AV_CODEC_ID_AV1 && !open_av1_decoder())
        return fail(error_.empty() ? "av1: libdav1d could not be opened" : error_);

    if (video_.stream->codecpar->codec_id == AV_CODEC_ID_AV1 && av1_ == nullptr)
    {
        // A decoder that opens but never emits a picture is a black screen the
        // viewer cannot recover from; probing turns that into a precise open
        // failure so the app falls back to the next format. Software AV1 on
        // this CPU is much slower than real time, so it gets a real window (2 s
        // / 24 access units) before a verdict instead of a handful of packets.
        probe_video_frames(kAv1ProbeFrames, kAv1ProbeWindowUs);
        if (!frame_seen_)
        {
            return fail(error_.empty()
                            ? "av1: the software decoder produced no frames in 2 s (this "
                              "console has no AV1 hardware path)"
                            : error_);
        }
    }

    if (audio_url.empty())
    {
        // Nothing about this is an error, but the reason for silence belongs in
        // the log rather than being inferred from the picture.
        log::line("ffmpeg: audio inactive: no audio url");
    }
    else if (sink == nullptr)
    {
        // The app must hand over the sink it started; without it nothing can be
        // heard and the video looks like a decoder bug. Loud on purpose.
        log::line("ffmpeg: audio disabled: audio url present but sink=null (defect)");
    }
    else
    {
        if (!open_demuxer(audio_, audio_url, false))
            return fail(error_);
        if (!init_audio_resampler())
            return fail(error_);
        const double rate = rate_.load();
        if (rate != 1.0 && !build_tempo(rate))
            rate_.store(1.0); // logged; the video plays at normal speed
        segment_clock_.reset(0.0, rate_.load());
        audio_active_ = true;
        log::line("ffmpeg: audio active sink=%p", static_cast<const void *>(sink));
    }

    open_deadline_us_.store(0);
    running_ = true;
    return true;
}

void FfmpegPlayer::open_hardware_decoder()
{
    if (decode_mode_ == DecodeMode::software)
        return;

    const AVCodecParameters &par = *video_.stream->codecpar;
    const Codec codec = codec_from_av_id(par.codec_id);
    if (!hui::ps5::videodec_supports(codec))
    {
        log::line("ffmpeg: no hardware path for %s, using software",
                  video_codec_label(par.codec_id));
        return;
    }

    if (codec == Codec::avc && par.profile != AV_PROFILE_H264_BASELINE &&
        par.profile != AV_PROFILE_H264_CONSTRAINED_BASELINE &&
        par.profile != AV_PROFILE_H264_MAIN && par.profile != AV_PROFILE_H264_EXTENDED &&
        par.profile != AV_PROFILE_H264_HIGH)
    {
        log::line("ffmpeg: H.264 profile %d is outside the hardware path, using software",
                  par.profile);
        return;
    }
    // VP9 Profile 0 only (8-bit 4:2:0, NV12 out). Profile 2 decodes to P010 on
    // the console, which the renderer does not take yet.
    const bool vp9_profile0 = par.profile == AV_PROFILE_VP9_0 ||
                              (par.profile == AV_PROFILE_UNKNOWN &&
                               (par.format == AV_PIX_FMT_YUV420P || par.format == AV_PIX_FMT_NONE));
    if (codec == Codec::vp9 && !vp9_profile0)
    {
        log::line("ffmpeg: VP9 profile %d (format %d) is outside the hardware path, using "
                  "software",
                  par.profile, par.format);
        return;
    }

    // AVC: MP4's length-prefixed NAL units to Annex B with SPS/PPS. VP9 has no
    // Annex B, but Videodec2 rejects a superframe whole, so each packet is
    // split into its frames (EVO-PLAYER-PS5 does the same).
    const char *const filter_name =
        codec == Codec::vp9 ? "vp9_superframe_split" : "h264_mp4toannexb";
    hardware_codec_ = codec;
    const AVBitStreamFilter *filter = av_bsf_get_by_name(filter_name);
    int result = filter != nullptr ? av_bsf_alloc(filter, &annex_b_) : AVERROR_BSF_NOT_FOUND;
    if (result == 0)
    {
        annex_b_->time_base_in = video_.stream->time_base;
        result = avcodec_parameters_copy(annex_b_->par_in, &par);
    }
    if (result == 0)
        result = av_bsf_init(annex_b_);
    if (result < 0)
    {
        fall_back_to_software(std::string(filter_name) + ": " + av_error(result));
        return;
    }

    hardware_packet_ = av_packet_alloc();
    hardware_.reset(new (std::nothrow) hui::ps5::HardwareDecoder());
    if (hardware_packet_ == nullptr || hardware_ == nullptr)
    {
        fall_back_to_software("could not allocate hardware playback state");
        return;
    }

    std::string reason;
    if (!hardware_->open(codec, par.width, par.height, &reason))
    {
        fall_back_to_software(reason);
        return;
    }
    wait_for_video_keyframe_ = true;
}

bool FfmpegPlayer::open_av1_decoder()
{
    Dav1dSettings settings;
    dav1d_default_settings(&settings);
    int threads = kDav1dThreads;
    int frame_delay = kDav1dFrameDelay;
    if (std::FILE *flag = std::fopen(kDav1dThreadsFlag, "rb"))
    {
        // "threads" or "threads frame_delay".
        int wanted = 0;
        int delay = 0;
        const int fields = std::fscanf(flag, "%d %d", &wanted, &delay);
        if (fields >= 1 && wanted >= 1 && wanted <= 16)
        {
            threads = wanted;
            frame_delay = wanted == 1 ? 1 : std::min(kDav1dFrameDelay, wanted);
            if (fields == 2 && delay >= 1 && delay <= wanted)
                frame_delay = delay;
        }
        std::fclose(flag);
        log::line("ffmpeg: av1 thread override (%s): %d threads, frame delay %d", kDav1dThreadsFlag,
                  threads, frame_delay);
    }
    settings.n_threads = threads;
    settings.max_frame_delay = frame_delay;
    settings.frame_size_limit = kDav1dFrameSizeLimit;
    settings.logger.callback = nullptr; // its messages are not for yt.log
    const int result = dav1d_open(&av1_, &settings);
    if (result < 0 || av1_ == nullptr)
    {
        av1_ = nullptr;
        error_ = "av1: dav1d_open failed (" + std::to_string(result) + ")";
        log::line("ffmpeg: %s", error_.c_str());
        return false;
    }
    av1_picture_queued_ = false;
    av1_recoveries_ = 0;
    av1_recovery_window_start_us_ = 0;
    av1_packets_ = 0;
    if (std::FILE *flag = std::fopen(kAv1FaultFlag, "rb"))
    {
        std::fclose(flag);
        av1_fault_ = true;
        log::line("ffmpeg: av1 fault injection armed (%s)", kAv1FaultFlag);
    }
    if (std::FILE *flag = std::fopen(kAv1DumpFlag, "rb"))
    {
        std::fclose(flag);
        av1_dump_ = std::fopen(kAv1DumpPath, "wb");
        av1_dumped_ = 0;
        if (av1_dump_ != nullptr)
        {
            // IVF file header (32 bytes): DKIF, version 0, header size,
            // fourcc AV01, size, time base (rate, scale), frames, unused.
            const AVCodecParameters &par = *video_.stream->codecpar;
            const AVRational tb = video_.stream->time_base;
            std::uint8_t header[32] = {'D', 'K', 'I', 'F', 0, 0, 32, 0, 'A', 'V', '0', '1'};
            const auto put16 = [&](int at, unsigned v)
            {
                header[at] = static_cast<std::uint8_t>(v);
                header[at + 1] = static_cast<std::uint8_t>(v >> 8);
            };
            const auto put32 = [&](int at, unsigned v)
            {
                for (int i = 0; i < 4; ++i)
                    header[at + i] = static_cast<std::uint8_t>(v >> (8 * i));
            };
            put16(12, static_cast<unsigned>(par.width));
            put16(14, static_cast<unsigned>(par.height));
            put32(16, static_cast<unsigned>(tb.den));
            put32(20, static_cast<unsigned>(tb.num));
            put32(24, static_cast<unsigned>(kAv1DumpPackets));
            std::fwrite(header, 1, sizeof(header), av1_dump_);
        }
        log::line("ffmpeg: av1 dump to %s: %s", kAv1DumpPath,
                  av1_dump_ != nullptr ? "open" : "failed");
    }
    wait_for_video_keyframe_ = true;
    log::line("ffmpeg: av1 decoder libdav1d %s, %d threads, frame delay %d, cpu flags 0x%x%s",
              dav1d_version(), threads, frame_delay, dav1d_cpu_flags,
              (dav1d_cpu_flags & 8u) != 0 ? " (AVX2)" : " (no AVX2: C fallback)");
    return true;
}

void FfmpegPlayer::close_av1_decoder()
{
    if (av1_dump_ != nullptr)
    {
        std::fclose(av1_dump_);
        av1_dump_ = nullptr;
    }
    dav1d_data_unref(&av1_data_);
    if (av1_ != nullptr)
        dav1d_close(&av1_);
    av1_ = nullptr;
    av1_picture_queued_ = false;
}

bool FfmpegPlayer::decode_av1_packet(const AVPacket *packet, std::string &reason)
{
    if (packet->size <= 0)
        return true;
    dav1d_data_unref(&av1_data_); // the pump only reads once it is empty
    std::uint8_t *const bytes =
        dav1d_data_create(&av1_data_, static_cast<std::size_t>(packet->size));
    if (bytes == nullptr)
    {
        fatal_.store(&kVideoMemoryError);
        return false;
    }
    std::memcpy(bytes, packet->data, static_cast<std::size_t>(packet->size));
    av1_data_.m.timestamp = packet->pts;
    if (av1_dump_ != nullptr)
    {
        // IVF frame: 4-byte size, 8-byte pts, then the packet as received.
        std::uint8_t frame_header[12];
        const auto size = static_cast<std::uint32_t>(packet->size);
        const auto pts = static_cast<std::uint64_t>(packet->pts);
        for (int i = 0; i < 4; ++i)
            frame_header[i] = static_cast<std::uint8_t>(size >> (8 * i));
        for (int i = 0; i < 8; ++i)
            frame_header[4 + i] = static_cast<std::uint8_t>(pts >> (8 * i));
        std::fwrite(frame_header, 1, sizeof(frame_header), av1_dump_);
        std::fwrite(packet->data, 1, size, av1_dump_);
        // Flushed every packet: the run this is for ends in a hang.
        std::fflush(av1_dump_);
        if (++av1_dumped_ >= kAv1DumpPackets)
        {
            std::fclose(av1_dump_);
            av1_dump_ = nullptr;
            log::line("ffmpeg: av1 dump complete (%d packets)", av1_dumped_);
        }
    }
    if (av1_fault_ && ++av1_packets_ == kAv1FaultPacket && packet->size > 16)
    {
        // Test switch only: damage the packet the way a broken transfer
        // would, so recovery can be checked on the console at will.
        std::memset(bytes + 8, 0xa5, static_cast<std::size_t>(packet->size) - 8);
        log::line("ffmpeg: av1 fault injection: packet %d corrupted", av1_packets_);
    }
    return feed_av1(reason);
}

bool FfmpegPlayer::feed_av1(std::string &reason)
{
    const std::int64_t decode_start = now_us();
    // dav1d's protocol (as libavcodec's libdav1d wrapper follows it): send
    // until it answers EAGAIN, then take pictures out WITHOUT sending in
    // between. Every send clears dav1d's drain flag, and only a get with that
    // flag set waits for a frame in flight and surfaces its error; a loop that
    // re-sends after every empty get spins forever once a frame fails.
    int no_progress = 0;
    while (av1_data_.sz > 0)
    {
        set_stage("dav1d_send_data");
        const int sent = dav1d_send_data(av1_, &av1_data_);
        if (sent < 0 && sent != DAV1D_ERR(EAGAIN))
        {
            dav1d_data_unref(&av1_data_);
            if (out_of_memory(sent))
                return false;
            reason = "dav1d_send_data failed (" + std::to_string(sent) + ")";
            return false;
        }
        const bool full = sent == DAV1D_ERR(EAGAIN);
        int taken = 0;
        if (!receive_av1_pictures(false, reason, full, &taken))
        {
            dav1d_data_unref(&av1_data_);
            return false;
        }
        if (!full || taken > 0)
        {
            no_progress = 0;
            continue;
        }
        if (video_queue_full())
            break; // the screen catches up first; the rest is sent later
        if (++no_progress >= kAv1NoProgressLimit)
        {
            dav1d_data_unref(&av1_data_);
            reason = "dav1d took no data and gave no picture";
            return false;
        }
    }
    set_stage("decode pass");
    // Wall time in dav1d, conversion included (the copy part is counted
    // separately by receive_av1_pictures).
    const std::int64_t spent = now_us() - decode_start;
    stats_decode_us_ += spent;
    stats_decode_max_us_ = std::max(stats_decode_max_us_, spent);
    return true;
}

bool FfmpegPlayer::recover_av1(const std::string &reason)
{
    const std::int64_t now = now_us();
    if (now - av1_recovery_window_start_us_ > kAv1RecoveryWindowUs)
    {
        av1_recovery_window_start_us_ = now;
        av1_recoveries_ = 0;
    }
    if (av1_ == nullptr || ++av1_recoveries_ > kAv1MaxRecoveries)
        return false;
    log::line("ffmpeg: av1 decode error (%s), resuming at the next keyframe (%d/%d)",
              reason.c_str(), av1_recoveries_, kAv1MaxRecoveries);
    dav1d_data_unref(&av1_data_);
    dav1d_flush(av1_);
    wait_for_video_keyframe_ = true;
    return true;
}

bool FfmpegPlayer::receive_av1_pictures(bool drain, std::string &reason, bool wait, int *taken)
{
    bool waited = false;
    int count = 0;
    for (;;)
    {
        if (taken != nullptr)
            *taken = count;
        // A full queue leaves the picture in dav1d until the screen has
        // taken one; emitting it would push out the picture that is due next.
        if (video_queue_full())
            return true;
        Dav1dPicture picture{};
        set_stage("dav1d_get_picture");
        const int result = dav1d_get_picture(av1_, &picture);
        if (result == DAV1D_ERR(EAGAIN) && (wait || drain) && !waited && count == 0)
        {
            // The first get after a send never waits (the send cleared the
            // drain flag); this second one does, and reports a failed frame.
            waited = true;
            continue;
        }
        if (result == DAV1D_ERR(EAGAIN))
        {
            if (drain)
            {
                video_.drained = true;
                log::line("ffmpeg: av1 video stream drained");
            }
            return true;
        }
        if (result < 0)
        {
            if (out_of_memory(result))
                return false;
            reason = "dav1d_get_picture failed (" + std::to_string(result) + ")";
            return false;
        }
        const bool high = picture.p.bpc > 8;
        if (picture.p.layout != DAV1D_PIXEL_LAYOUT_I420 || picture.p.bpc > 10)
        {
            dav1d_picture_unref(&picture);
            reason = "only 4:2:0 at 8 or 10 bits is supported";
            return false;
        }
        AVFrame frame{};
        frame.format = high ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P;
        frame.width = picture.p.w;
        frame.height = picture.p.h;
        frame.data[0] = static_cast<std::uint8_t *>(picture.data[0]);
        frame.data[1] = static_cast<std::uint8_t *>(picture.data[1]);
        frame.data[2] = static_cast<std::uint8_t *>(picture.data[2]);
        frame.linesize[0] = static_cast<int>(picture.stride[0]);
        frame.linesize[1] = static_cast<int>(picture.stride[1]);
        frame.linesize[2] = static_cast<int>(picture.stride[1]);
        frame.pts = picture.m.timestamp;
        frame.best_effort_timestamp = picture.m.timestamp;
        frame.colorspace = video_.stream->codecpar->color_space;
        frame.color_range = picture.seq_hdr != nullptr && picture.seq_hdr->color_range
                                ? AVCOL_RANGE_JPEG
                                : AVCOL_RANGE_MPEG;
        ++progress_;
        ++count;
        const int bpc = picture.p.bpc;
        const std::int64_t copy_start = now_us();
        const bool queued = drop_late_video(frame_pts(&frame)) || emit_video(&frame);
        stats_copy_us_ += now_us() - copy_start;
        ++stats_frames_;
        dav1d_picture_unref(&picture);
        if (!queued)
        {
            reason = "could not queue an AV1 picture";
            return false;
        }
        if (!av1_picture_queued_)
        {
            log::line("ffmpeg: av1 software decode active (libdav1d, %d-bit %dx%d)", bpc,
                      frame.width, frame.height);
            av1_picture_queued_ = true;
        }
    }
}

void FfmpegPlayer::fall_back_to_software(const std::string &reason)
{
    if (video_.stream->codecpar->height > kSoftwareMaxHeight)
    {
        log::line("ffmpeg: hardware decode unavailable: %s, stopping above 1080p", reason.c_str());
        fatal_.store(&kSoftwareLimitError);
    }
    else
        log::line("ffmpeg: hardware decode unavailable: %s, using software", reason.c_str());
    if (hardware_ != nullptr)
    {
        // Queued pictures may still live in this decoder's slots, and the
        // renderer may be uploading the one on screen right now: the frame
        // thread drops them and destroys the decoder (poll_frame()).
        std::lock_guard<std::mutex> lock(mutex_);
        if (retired_hardware_ != nullptr)
            log::line("ffmpeg: a second hardware decoder retired before the first was freed");
        else
            retired_hardware_ = std::move(hardware_);
    }
    hardware_.reset();
    av_bsf_free(&annex_b_);
    av_packet_free(&hardware_packet_);
    hardware_pts_count_ = 0;
    hardware_picture_queued_ = false;
}

bool FfmpegPlayer::rewind_software_video()
{
    if (hardware_start_pts_ == AV_NOPTS_VALUE)
        return false;

    const auto start = hardware_start_pts_;
    hardware_start_pts_ = AV_NOPTS_VALUE;
    hold_reader();
    const int result = avformat_seek_file(video_.format, video_.stream_index, INT64_MIN, start,
                                          start, AVSEEK_FLAG_BACKWARD);
    resume_reader();
    if (result < 0)
    {
        log::line("ffmpeg: software fallback could not rewind video: %s", av_error(result).c_str());
        return false;
    }
    avcodec_flush_buffers(video_.codec);
    video_.eof = false;
    wait_for_video_keyframe_ = true;
    return true;
}

bool FfmpegPlayer::decode_hardware_packet(const AVPacket *packet, std::string &reason)
{
    // Preserve the original packet for software fallback: the filter gets its
    // own reference. One packet can come out as several units (the frames of
    // a VP9 superframe), so the filter is drained until it asks for more.
    int result = av_packet_ref(hardware_packet_, packet);
    if (result == 0)
        result = av_bsf_send_packet(annex_b_, hardware_packet_);
    if (result < 0)
    {
        av_packet_unref(hardware_packet_);
        reason = std::string(annex_b_ != nullptr ? annex_b_->filter->name : "bsf") + ": " +
                 av_error(result);
        return false;
    }
    for (;;)
    {
        result = av_bsf_receive_packet(annex_b_, hardware_packet_);
        if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
            return true;
        if (result < 0)
        {
            reason = std::string(annex_b_->filter->name) + ": " + av_error(result);
            return false;
        }
        const bool decoded = decode_hardware_unit(reason);
        av_packet_unref(hardware_packet_);
        if (!decoded)
            return false;
    }
}

bool FfmpegPlayer::decode_hardware_unit(std::string &reason)
{
    const std::uint8_t *const data = hardware_packet_->data;
    const std::size_t size = static_cast<std::size_t>(hardware_packet_->size);
    const bool shown = hardware_codec_ != Codec::vp9 || vp9_frame_is_shown(data, size);
    const std::int64_t pts = hardware_packet_->pts;
    if (shown)
    {
        if (hardware_pts_count_ == hardware_pts_.size())
        {
            reason = "videodec2 did not keep up with incoming access units";
            return false;
        }
        hardware_pts_[hardware_pts_count_++] = pts;
    }
    hui::ps5::DecodedPicture picture;
    const std::int64_t decode_start = now_us();
    set_stage("videodec2 decode");
    const bool decoded = hardware_->decode(data, size, pts, picture, &reason);
    set_stage("video pump");
    const std::int64_t decode_us = now_us() - decode_start;
    stats_decode_us_ += decode_us;
    stats_decode_max_us_ = std::max(stats_decode_max_us_, decode_us);
    if (!decoded)
        return false;
    if (!shown)
    {
        // A hidden VP9 frame only feeds the references: whatever it produced
        // goes straight back, unpaired and unshown.
        if (picture.y != nullptr)
            hardware_->release_picture(picture.slot);
        return true;
    }
    return emit_hardware_picture(picture, reason);
}

bool FfmpegPlayer::emit_hardware_picture(const hui::ps5::DecodedPicture &picture,
                                         std::string &reason)
{
    if (picture.y == nullptr)
        return true;

    // From here on the slot is ours: every path below queues it or hands it
    // back, or the decoder would run out of output slots.
    if (hardware_pts_count_ == 0)
    {
        hardware_->release_picture(picture.slot);
        reason = "videodec2 returned a picture without a pending access unit";
        return false;
    }
    // Videodec2 returns AVC pictures in display order. Take the earliest
    // outstanding PTS to account for B-frames arriving in decode order.
    auto end = hardware_pts_.begin() + hardware_pts_count_;
    const auto next = std::min_element(hardware_pts_.begin(), end);
    const std::int64_t pts = *next;
    *next = *(end - 1);
    --hardware_pts_count_;
    if ((pts != AV_NOPTS_VALUE && hardware_start_pts_ != AV_NOPTS_VALUE &&
         pts < hardware_start_pts_) ||
        drop_late_video(pts_seconds(pts)))
    {
        hardware_->release_picture(picture.slot);
        return true;
    }

    // The picture is packed into a pool slot here, on the decode thread, and
    // the decoder slot goes straight back. Queueing the slot in place would
    // save this copy, but the renderer would then have to upload the slot's
    // padded layout (2048-byte rows, 1088 coded rows): a texture buffer that
    // size is refused by ps5-opengl (every draw rejected, a black screen), and
    // the per-plane glTexSubImage2D route waits on the GPU (~33 ms a frame).
    // The packed width*height*3/2 buffer is the shape the renderer is proven
    // with, and the copy costs the decode thread a few milliseconds.
    AVFrame frame{};
    frame.format = AV_PIX_FMT_NV12;
    frame.width = picture.width;
    frame.height = picture.height;
    frame.data[0] = picture.y;
    frame.data[1] = picture.uv;
    frame.linesize[0] = picture.pitch;
    frame.linesize[1] = picture.pitch;
    frame.pts = pts;
    frame.best_effort_timestamp = pts;
    frame.colorspace = video_.stream->codecpar->color_space;
    frame.color_range = video_.stream->codecpar->color_range;
    const std::int64_t copy_start = now_us();
    const bool queued = emit_video(&frame);
    stats_copy_us_ += now_us() - copy_start;
    ++stats_frames_;
    hardware_->release_picture(picture.slot);
    if (fatal_.load())
        return true;
    if (!queued)
    {
        reason = "could not queue the Videodec2 NV12 picture";
        return false;
    }
    ++progress_;
    if (!hardware_picture_queued_)
    {
        log::line("ffmpeg: hardware decode active (Videodec2 %s, NV12 planes)",
                  codec_label(hardware_codec_));
        hardware_picture_queued_ = true;
    }
    return true;
}

void FfmpegPlayer::drain_hardware_video()
{
    std::string reason;
    hui::ps5::DecodedPicture picture;
    if (!hardware_->flush(picture, &reason) || !emit_hardware_picture(picture, reason))
    {
        const bool retry_from_start = !hardware_picture_queued_;
        fall_back_to_software(reason);
        if (fatal_.load())
            return;
        if (!retry_from_start || !rewind_software_video())
            avcodec_send_packet(video_.codec, nullptr);
        return;
    }
    if (picture.y == nullptr)
    {
        if (!hardware_picture_queued_)
        {
            fall_back_to_software("Videodec2 reached the end without a picture");
            if (fatal_.load())
                return;
            if (!rewind_software_video())
                avcodec_send_packet(video_.codec, nullptr);
            return;
        }
        video_.drained = true;
        log::line("ffmpeg: hardware video stream drained");
    }
}

void FfmpegPlayer::close()
{
    release();
    fatal_.store(nullptr);
    error_.clear();
}

bool FfmpegPlayer::open_demuxer(Demuxer &demuxer, const std::string &url, bool video)
{
    AVFormatContext *format = avformat_alloc_context();
    if (format == nullptr)
    {
        error_ = "avformat_alloc_context failed";
        return false;
    }
    format->interrupt_callback.callback = &FfmpegPlayer::interrupt_cb;
    format->interrupt_callback.opaque = this;

    const bool http = is_http_url(url);
    int result = 0;
    if (http)
    {
        demuxer.avio = std::make_unique<CurlAvio>();
        log::line("ffmpeg: open %s host=%s", video ? "video" : "audio",
                  sanitize_url_for_log(url).c_str());
        std::string avio_error;
        if (!demuxer.avio->open(url, &FfmpegPlayer::interrupt_cb, this, &avio_error))
        {
            error_ = avio_error.empty() ? "curl_avio open failed" : avio_error;
            avformat_close_input(&format);
            demuxer.avio.reset();
            return false;
        }
        format->pb = demuxer.avio->avio_context();
        format->flags |= AVFMT_FLAG_CUSTOM_IO;
        result = avformat_open_input(&format, nullptr, nullptr, nullptr);
    }
    else
    {
        log::line("ffmpeg: open %s local", video ? "video" : "audio");
        result = avformat_open_input(&format, url.c_str(), nullptr, nullptr);
    }
    if (result < 0)
    {
        if (demuxer.avio && !demuxer.avio->last_error().empty())
            error_ = demuxer.avio->last_error();
        else
            error_ = "avformat_open_input: " + av_error(result);
        avformat_close_input(&format);
        demuxer.avio.reset();
        return false;
    }
    demuxer.format = format;

    result = avformat_find_stream_info(demuxer.format, nullptr);
    log::line("ffmpeg: find_stream_info %s -> %d", video ? "video" : "audio", result);
    if (result < 0)
    {
        error_ = "avformat_find_stream_info: " + av_error(result);
        return false;
    }

    const AVCodec *decoder = nullptr;
    const AVMediaType type = video ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO;
    const int index = av_find_best_stream(demuxer.format, type, -1, -1, &decoder, 0);
    if (index < 0)
    {
        error_ = std::string(video ? "no video stream: " : "no audio stream: ") + av_error(index);
        return false;
    }
    demuxer.stream = demuxer.format->streams[index];
    demuxer.stream_index = index;
    if (video && demuxer.stream->codecpar->height > kSoftwareMaxHeight &&
        (decode_mode_ == DecodeMode::software ||
         demuxer.stream->codecpar->codec_id == AV_CODEC_ID_AV1))
    {
        error_ = kSoftwareLimitError;
        return false;
    }

    {
        const AVCodecParameters *parameters = demuxer.stream->codecpar;
        const int first = video ? parameters->width : parameters->sample_rate;
        const int second = video ? parameters->height : parameters->ch_layout.nb_channels;
        log::line("ffmpeg: %s stream %s %dx%d", video ? "video" : "audio",
                  avcodec_get_name(parameters->codec_id), first, second);
    }

    const AVCodec *codec =
        decoder != nullptr ? decoder : avcodec_find_decoder(demuxer.stream->codecpar->codec_id);
    if (codec == nullptr)
    {
        // AV1 is named so the app can skip it: its absence is a property of this
        // ffmpeg build, not of the stream.
        error_ = video && demuxer.stream->codecpar->codec_id == AV_CODEC_ID_AV1
                     ? "av1: no decoder in this build"
                     : "no decoder for stream";
        return false;
    }

    demuxer.codec = avcodec_alloc_context3(codec);
    if (demuxer.codec == nullptr)
    {
        error_ = "avcodec_alloc_context3 failed";
        return false;
    }
    result = avcodec_parameters_to_context(demuxer.codec, demuxer.stream->codecpar);
    if (result < 0)
    {
        error_ = "avcodec_parameters_to_context: " + av_error(result);
        return false;
    }
    demuxer.codec->pkt_timebase = demuxer.stream->time_base;
    demuxer.codec->thread_count = kDecoderThreads;
    result = avcodec_open2(demuxer.codec, codec, nullptr);
    if (result < 0)
    {
        error_ = "avcodec_open2: " + av_error(result);
        return false;
    }

    const char *const id_name = avcodec_get_name(demuxer.stream->codecpar->codec_id);
    if (video)
    {
        // Frame rate sets what "the decoder keeps up" means. The stored value
        // is the interval, not the rate. A wrong or absent value (0/0 in some
        // fragmented answers) falls back to 30 fps.
        AVRational rate = demuxer.stream->avg_frame_rate;
        if (rate.num <= 0 || rate.den <= 0)
        {
            rate = demuxer.stream->r_frame_rate;
        }
        double fps = rate.num > 0 && rate.den > 0 ? av_q2d(rate) : 0.0;
        if (!(fps > 0.0) || fps > 1000.0)
        {
            fps = 30.0;
        }
        video_interval_s_ = 1.0 / fps;
        log::line("ffmpeg: video codec %s (sw) decoder=%s threads=%d fps=%.2f", id_name,
                  codec->name, demuxer.codec->thread_count, fps);
    }
    else
    {
        char layout[64] = {};
        if (av_channel_layout_describe(&demuxer.codec->ch_layout, layout, sizeof(layout)) < 0)
        {
            std::strcpy(layout, "unknown");
        }
        const char *const sample_format = av_get_sample_fmt_name(demuxer.codec->sample_fmt);
        log::line("ffmpeg: audio codec %s (sw) decoder=%s rate=%d layout=%s fmt=%s", id_name,
                  codec->name, demuxer.codec->sample_rate, layout,
                  sample_format != nullptr ? sample_format : "none");
    }

    demuxer.packet = av_packet_alloc();
    demuxer.frame = av_frame_alloc();
    if (demuxer.packet == nullptr || demuxer.frame == nullptr)
    {
        error_ = "av_packet_alloc/av_frame_alloc failed";
        return false;
    }
    return true;
}

bool FfmpegPlayer::init_audio_resampler()
{
    if (audio_.codec == nullptr)
    {
        error_ = "no audio codec";
        return false;
    }
    AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout in_layout = audio_.codec->ch_layout;
    if (in_layout.nb_channels <= 0)
    {
        av_channel_layout_default(&in_layout, 2);
    }
    const int in_rate = audio_.codec->sample_rate > 0 ? audio_.codec->sample_rate : kOutputRate;
    char layout[64] = {};
    if (av_channel_layout_describe(&in_layout, layout, sizeof(layout)) < 0)
    {
        std::strcpy(layout, "unknown");
    }
    const char *const sample_format = av_get_sample_fmt_name(audio_.codec->sample_fmt);
    int result = swr_alloc_set_opts2(&swr_, &out_layout, AV_SAMPLE_FMT_FLT, kOutputRate, &in_layout,
                                     audio_.codec->sample_fmt, in_rate, 0, nullptr);
    if (result < 0 || swr_ == nullptr)
    {
        error_ = "swr_alloc_set_opts2: " + av_error(result < 0 ? result : AVERROR(ENOMEM));
        log::line("ffmpeg: audio resampler failed: %s (in=%d Hz %s %s)", error_.c_str(), in_rate,
                  layout, sample_format != nullptr ? sample_format : "none");
        return false;
    }
    result = swr_init(swr_);
    if (result < 0)
    {
        error_ = "swr_init: " + av_error(result);
        log::line("ffmpeg: audio resampler failed: %s (in=%d Hz %s %s)", error_.c_str(), in_rate,
                  layout, sample_format != nullptr ? sample_format : "none");
        return false;
    }
    log::line("ffmpeg: audio resampler %d Hz %s %s -> %d Hz stereo flt", in_rate, layout,
              sample_format != nullptr ? sample_format : "none", kOutputRate);
    return true;
}

std::string FfmpegPlayer::make_quality_label() const
{
    if (video_.stream == nullptr)
    {
        return std::string();
    }
    int height = video_.stream->codecpar->height;
    if (height <= 0 && video_.codec != nullptr)
    {
        height = video_.codec->height;
    }
    return std::to_string(height) + "p " + video_codec_label(video_.stream->codecpar->codec_id);
}

void FfmpegPlayer::update()
{
    if (!running_ || fatal_.load())
    {
        return;
    }
    if (!worker_started_ && !worker_failed_)
    {
        start_worker();
    }
    if (!worker_started_)
    {
        // No worker thread: the old frame-thread path, one bounded slice per
        // frame. Uncontended, the lock costs nothing.
        std::lock_guard<std::mutex> lock(decode_mutex_);
        run_pass(kUpdateBudgetUs, true);
    }
    // Stall watchdog: a decode pass is normally milliseconds. One that runs
    // past kStallWarnUs is blocked or spinning in a call, and only this line
    // names which (once per stall).
    const std::int64_t pass_started = pass_started_us_.load();
    if (pass_started != 0 && now_us() - pass_started > kStallWarnUs)
    {
        if (!stall_logged_)
        {
            stall_logged_ = true;
            log::line("ffmpeg: decode thread stalled %d s in %s",
                      static_cast<int>((now_us() - pass_started) / 1'000'000),
                      pass_stage_.load(std::memory_order_relaxed));
        }
    }
    else if (pass_started == 0 && stall_logged_)
    {
        stall_logged_ = false;
        log::line("ffmpeg: decode thread running again");
    }
    if (!paused_)
    {
        if (audio_active_ && audio_drained_flag_.load())
        {
            // The audio path is spent (EOF, a failed decoder or a dead read):
            // an audio clock that will never advance again must not hold the
            // picture. The wall clock takes over from the position the audio
            // clock had reached, exactly as for video-only playback, so the
            // queued pictures keep presenting instead of being held forever.
            // Clearing audio_active_ also makes this fire once.
            audio_active_ = false;
            if (!wall_anchor_)
            {
                wall_anchor_ = true;
                wall_last_ = std::chrono::steady_clock::now();
            }
            log::line("ffmpeg: audio ended, clock on the wall clock");
        }
        update_clock();
    }
    if (video_drained_flag_.load())
    {
        ended_ = true;
    }
}

bool FfmpegPlayer::run_pass(std::int64_t budget_us, bool log_budget)
{
    const std::int64_t start_us = now_us();
    update_deadline_us_.store(start_us + budget_us);
    pass_started_us_.store(start_us);
    const std::uint64_t before = progress_;
    if (!paused_)
    {
        // A decoder that fell behind gets the pass first; otherwise audio
        // goes first so the sink's cushion never runs dry behind the video.
        const bool starved = video_queue_size() < kVideoStarvedDepth;
        if (starved)
        {
            set_stage("video pump");
            pump_video(kVideoPacketsPerUpdate);
        }
        if (audio_active_)
        {
            set_stage("audio pump");
            pump_audio(kAudioPacketsPerUpdate);
        }
        if (!starved)
        {
            set_stage("video pump");
            pump_video(kVideoPacketsPerUpdate);
        }
    }
    set_stage("idle");
    pass_started_us_.store(0);
    const std::int64_t elapsed_us = now_us() - start_us;
    const bool budget_reached = out_of_time();
    update_deadline_us_.store(0);
    video_drained_flag_.store(video_.drained);
    audio_drained_flag_.store(audio_.drained);
    note_pipeline_stats();
    if (budget_reached && log_budget)
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - last_budget_log_ >= std::chrono::seconds(1))
        {
            last_budget_log_ = now;
            log::line("ffmpeg: read budget reached (%d ms)", static_cast<int>(elapsed_us / 1000));
        }
    }
    return progress_ != before;
}

void *FfmpegPlayer::worker_entry(void *opaque)
{
    const log::ThreadRole role("decode", measure_stacks());
    static_cast<FfmpegPlayer *>(opaque)->worker_loop();
    return nullptr;
}

void FfmpegPlayer::start_worker()
{
    // The reader first: while reader_started_ is false the worker reads
    // video_.format itself. Started the other way round, its first reads were
    // still going on when the reader began its own on the same context: two
    // threads in one demuxer and TLS connection, which gave garbage packets,
    // TLS errors, a broken heap and the crashes of T-040.
#if PREVIEW_STRESS
    const bool reader_first = !hui::ps5::stress::switches().old_order;
    if (reader_first)
#endif
        start_reader();
    worker_stop_.store(false);
    pthread_attr_t attributes;
    bool created = pthread_attr_init(&attributes) == 0;
    if (created)
    {
        pthread_attr_setstacksize(&attributes, kWorkerStack);
        created = pthread_create(&worker_, &attributes, &FfmpegPlayer::worker_entry, this) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!created)
    {
        worker_failed_ = true;
        stop_reader();
        log::line("ffmpeg: decode thread unavailable, decoding on the frame thread");
        return;
    }
    worker_started_ = true;
    log::line("ffmpeg: decode thread started");
#if PREVIEW_STRESS
    if (!reader_first)
    {
        // The two only collide while the worker reads what had already arrived, a
        // fraction of a millisecond. Try another moment with every video.
        static std::atomic<int> turn{0};
        const std::int64_t until = now_us() + turn++ % 8 * 50;
        while (now_us() < until)
        {
        }
        start_reader();
    }
#endif
}

void FfmpegPlayer::stop_worker()
{
    // The worker first: it looks at reader_started_ to decide who reads
    // video_.format, so that must not change under it. abort_ (set by release)
    // cuts both threads' reads, and neither waits for the other to go on.
    if (worker_started_)
    {
        worker_stop_.store(true);
        pthread_join(worker_, nullptr);
        worker_started_ = false;
        worker_stop_.store(false);
    }
    stop_reader();
}

void FfmpegPlayer::worker_loop()
{
    while (!worker_stop_.load() && !fatal_.load())
    {
        if (preempt_.load())
        {
            // seek() wants decode_mutex_; std::mutex is not fair, so step
            // aside instead of re-taking it straight away.
            std::this_thread::sleep_for(std::chrono::microseconds(kWorkerIdleUs / 2));
            continue;
        }
        bool progressed = false;
        {
            std::lock_guard<std::mutex> lock(decode_mutex_);
            const bool finished = video_.drained && (!audio_active_ || audio_.drained);
            if (!paused_ && !finished && !abort_.load())
                progressed = run_pass(kWorkerSliceUs, false);
        }
        if (!progressed)
            std::this_thread::sleep_for(std::chrono::microseconds(kWorkerIdleUs));
    }
}

void *FfmpegPlayer::reader_entry(void *opaque)
{
    const log::ThreadRole role("reader", measure_stacks());
    static_cast<FfmpegPlayer *>(opaque)->reader_loop();
    return nullptr;
}

void FfmpegPlayer::start_reader()
{
    if (reader_started_ || video_.format == nullptr)
        return;
    reader_stop_.store(false);
    reader_hold_.store(false);
    {
        std::lock_guard<std::mutex> lock(packets_mutex_);
        reader_status_ = video_.eof ? AVERROR_EOF : 0;
    }
    pthread_attr_t attributes;
    bool created = pthread_attr_init(&attributes) == 0;
    if (created)
    {
        pthread_attr_setstacksize(&attributes, 1024u * 1024u); // TLS reconnects run here
        created = pthread_create(&reader_, &attributes, &FfmpegPlayer::reader_entry, this) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!created)
    {
        log::line("ffmpeg: read-ahead thread unavailable, reading on the decode thread");
        return;
    }
    reader_started_ = true;
    log::line("ffmpeg: read-ahead thread started (%zu MB)", kReadAheadBytes / (1024u * 1024u));
}

void FfmpegPlayer::stop_reader()
{
    if (!reader_started_)
        return;
    reader_stop_.store(true);
    reader_hold_.store(true); // cuts a read in progress
    pthread_join(reader_, nullptr);
    reader_started_ = false;
    reader_thread_known_.store(false);
    reader_hold_.store(false);
    reader_stop_.store(false);
    clear_read_ahead();
}

void FfmpegPlayer::reader_loop()
{
    reader_thread_ = pthread_self();
    reader_thread_known_.store(true);
    int errors = 0;
    AVPacket *packet = av_packet_alloc();
    if (!packet)
    {
        fatal_.store(&kVideoMemoryError);
        return;
    }
    while (!reader_stop_.load() && !fatal_.load())
    {
        bool idle = reader_hold_.load();
        if (!idle)
        {
            std::lock_guard<std::mutex> lock(packets_mutex_);
            idle = reader_status_ != 0 || packets_bytes_ >= kReadAheadBytes ||
                   packets_.size() >= kReadAheadPackets;
        }
        if (idle)
        {
            std::this_thread::sleep_for(std::chrono::microseconds(kReaderIdleUs));
            continue;
        }

        std::unique_lock<std::mutex> demux(demux_mutex_);
        if (reader_hold_.load())
            continue; // a seek wants the demuxer; it is re-checked above
        const int read = av_read_frame(video_.format, packet);
        if (out_of_memory(read))
            break;
        if (video_.avio && video_.avio->tls_failed())
        {
            fatal_.store(&kVideoTlsError);
            break;
        }
        // demux_mutex_ stays locked until the result is in the queue. Were it
        // free earlier, a whole seek could pass in between (hold, clear, seek,
        // resume) and a packet from the old position would land after it.

        if (read >= 0)
        {
            errors = 0;
            if (packet->stream_index != video_.stream_index)
            {
                av_packet_unref(packet);
                continue;
            }
            AVPacket *queued = av_packet_alloc();
            if (queued == nullptr)
            {
                fatal_.store(&kVideoMemoryError);
                break;
            }
            av_packet_move_ref(queued, packet);
            std::lock_guard<std::mutex> lock(packets_mutex_);
            if (reader_hold_.load())
            {
                // Read from before a seek's position: not part of the new one.
                av_packet_free(&queued);
                continue;
            }
            if (packets_.empty())
                read_ahead_front_pts_ = queued->pts;
            read_ahead_back_pts_ = queued->pts;
            packets_bytes_ += static_cast<std::size_t>(queued->size);
            reader_bytes_ += static_cast<std::uint64_t>(queued->size);
            packets_.push_back(queued);
            continue;
        }
        if (read == AVERROR_EXIT || read == AVERROR(EAGAIN))
        {
            // Cut by a seek or close(), or nothing yet: the loop decides.
            demux.unlock();
            std::this_thread::sleep_for(std::chrono::microseconds(kReaderIdleUs));
            continue;
        }
        if (read == AVERROR_EOF || ++errors >= kReaderMaxErrors)
        {
            if (read != AVERROR_EOF)
                log::line("ffmpeg: video read-ahead stopped: %s (%d)", av_error(read).c_str(),
                          read);
            std::lock_guard<std::mutex> lock(packets_mutex_);
            if (!reader_hold_.load())
                reader_status_ = read;
            continue;
        }
        log::line("ffmpeg: video read-ahead read failed: %s (%d), failure %d/%d",
                  av_error(read).c_str(), read, errors, kReaderMaxErrors);
    }
    av_packet_free(&packet);
}

int FfmpegPlayer::read_video_packet(AVPacket *packet)
{
    if (!reader_started_)
        return av_read_frame(video_.format, packet);
    std::lock_guard<std::mutex> lock(packets_mutex_);
    if (packets_.empty())
        return reader_status_ != 0 ? reader_status_ : AVERROR(EAGAIN);
    AVPacket *front = packets_.front();
    packets_.pop_front();
    packets_bytes_ -= static_cast<std::size_t>(front->size);
    read_ahead_front_pts_ = packets_.empty() ? AV_NOPTS_VALUE : packets_.front()->pts;
    av_packet_move_ref(packet, front);
    av_packet_free(&front);
    return 0;
}

void FfmpegPlayer::clear_read_ahead()
{
    std::lock_guard<std::mutex> lock(packets_mutex_);
    for (AVPacket *packet : packets_)
        av_packet_free(&packet);
    packets_.clear();
    packets_bytes_ = 0;
    read_ahead_front_pts_ = AV_NOPTS_VALUE;
    read_ahead_back_pts_ = AV_NOPTS_VALUE;
}

void FfmpegPlayer::hold_reader()
{
    if (!reader_started_)
        return;
    reader_hold_.store(true);
    demux_mutex_.lock(); // the reader's read is cut and it lets go
    clear_read_ahead();
}

void FfmpegPlayer::resume_reader()
{
    if (!reader_started_)
        return;
    {
        std::lock_guard<std::mutex> lock(packets_mutex_);
        reader_status_ = 0;
    }
    demux_mutex_.unlock();
    reader_hold_.store(false);
}

void FfmpegPlayer::note_pipeline_stats()
{
    const std::int64_t now = now_us();
    if (stats_start_us_ == 0)
    {
        stats_start_us_ = now;
        return;
    }
    const std::int64_t elapsed = now - stats_start_us_;
    if (elapsed < 2'000'000)
        return;
    std::size_t queued_bytes = 0;
    double ahead_s = 0.0;
    std::uint64_t bytes = 0;
    {
        std::lock_guard<std::mutex> lock(packets_mutex_);
        queued_bytes = packets_bytes_;
        bytes = reader_bytes_;
        if (video_.stream != nullptr && read_ahead_front_pts_ != AV_NOPTS_VALUE &&
            read_ahead_back_pts_ != AV_NOPTS_VALUE)
            ahead_s = static_cast<double>(read_ahead_back_pts_ - read_ahead_front_pts_) *
                      av_q2d(video_.stream->time_base);
    }
    const double seconds = static_cast<double>(elapsed) / 1.0e6;
    if (reader_started_)
        log::line("ffmpeg: net %.1f Mbit/s, read-ahead %.1f s (%zu KB)",
                  static_cast<double>(bytes - stats_reader_bytes_) * 8.0 / 1.0e6 / seconds, ahead_s,
                  queued_bytes / 1024u);
    if (stats_frames_ > 0)
        log::line("ffmpeg: %s %d frames decode=%.2f/%.2f ms copy=%.2f ms (mean/max, mean)",
                  av1_ != nullptr ? "av1" : "hw", stats_frames_,
                  static_cast<double>(stats_decode_us_) / 1000.0 / stats_frames_,
                  static_cast<double>(stats_decode_max_us_) / 1000.0,
                  static_cast<double>(stats_copy_us_) / 1000.0 / stats_frames_);
    stats_reader_bytes_ = bytes;
    stats_start_us_ = now;
    stats_decode_us_ = stats_copy_us_ = stats_decode_max_us_ = 0;
    stats_frames_ = 0;
}

bool FfmpegPlayer::video_queue_full()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return video_queue_.size() >= video_queue_depth_;
}

std::size_t FfmpegPlayer::video_queue_size()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return video_queue_.size();
}

// open() runs this before playback. The packets it consumes are decoded for
// real: their pictures go through emit_video, so the probe costs nothing beyond
// the frames it needs to prove that the decoder works at all. It gives up after
// `packets` access units or `window_us` of wall time, whichever comes first.
void FfmpegPlayer::probe_video_frames(int packets, std::int64_t window_us)
{
    int sent = 0;
    const std::int64_t window_deadline = now_us() + window_us;
    while (sent < packets && !video_.drained && !frame_seen_)
    {
        if (abort_.load() || now_us() >= open_deadline_us_.load() || now_us() >= window_deadline)
        {
            return;
        }
        const int received = avcodec_receive_frame(video_.codec, video_.frame);
        if (received == 0)
        {
            emit_video(video_.frame);
            av_frame_unref(video_.frame);
            continue;
        }
        if (received != AVERROR(EAGAIN))
        {
            return; // end of stream, or a decoder that refuses the stream
        }
        const int read = av_read_frame(video_.format, video_.packet);
        if (read < 0)
        {
            // A failed probe read (403, timeout, a cut) is a stream problem,
            // not a decoder one: keep its exact reason so open() reports that
            // and the caller's format fallback reacts to it, instead of the
            // misleading "produced no frames". End of stream before a picture
            // keeps that wording, because there the decoder really produced
            // nothing, and a cut by the open deadline is reported as the open
            // timeout it is.
            if (read != AVERROR_EOF && !is_interrupt_error(read))
            {
                log::line("ffmpeg: video probe read failed: %s (%d)", av_error(read).c_str(), read);
                if (error_.empty())
                {
                    error_ = "av1: probe read failed: " + av_error(read);
                }
            }
            return;
        }
        if (video_.packet->stream_index != video_.stream_index)
        {
            av_packet_unref(video_.packet);
            continue;
        }
        ++sent;
        int result = avcodec_send_packet(video_.codec, video_.packet);
        while (result == AVERROR(EAGAIN) && !frame_seen_)
        {
            const int drain = avcodec_receive_frame(video_.codec, video_.frame);
            if (drain != 0)
            {
                break;
            }
            emit_video(video_.frame);
            av_frame_unref(video_.frame);
            result = avcodec_send_packet(video_.codec, video_.packet);
        }
        av_packet_unref(video_.packet);
    }
}

std::int64_t FfmpegPlayer::frame_interval_us() const
{
    const double interval = video_interval_s_ > 0.0 ? video_interval_s_ : 1.0 / 30.0;
    return static_cast<std::int64_t>(interval * 1.0e6);
}

void FfmpegPlayer::note_decode_slow(std::int64_t spent_us)
{
    if (spent_us <= frame_interval_us())
    {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - last_decode_log_ < std::chrono::seconds(1))
    {
        return;
    }
    last_decode_log_ = now;
    log::line("ffmpeg: decode slow (%d ms/frame, %s)", static_cast<int>(spent_us / 1000),
              video_.stream != nullptr ? video_codec_label(video_.stream->codecpar->codec_id)
                                       : "?");
}

void FfmpegPlayer::note_video_drop()
{
    const auto now = std::chrono::steady_clock::now();
    if (now - last_drop_log_ < std::chrono::seconds(1))
    {
        return;
    }
    last_drop_log_ = now;
    log::line("ffmpeg: video dropped %llu late frames (picture behind the audio clock)",
              static_cast<unsigned long long>(video_frames_dropped_));
}

void FfmpegPlayer::note_audio_silence(const char *reason)
{
    const auto now = std::chrono::steady_clock::now();
    if (audio_silence_reason_ == reason && now - last_audio_log_ < std::chrono::seconds(1))
    {
        return;
    }
    audio_silence_reason_ = reason;
    last_audio_log_ = now;
    log::line("ffmpeg: audio silent: %s", reason);
}

void FfmpegPlayer::note_buffer_acquire(int index, std::size_t size)
{
    const auto now = std::chrono::steady_clock::now();
    if (now - last_acquire_log_ < std::chrono::seconds(1))
    {
        return;
    }
    last_acquire_log_ = now;
    log::line("ffmpeg: video buffer acquired index=%d size=%zu pool=%zu free=%zu", index, size,
              video_buffer_count_, video_free_count_);
}

void FfmpegPlayer::note_buffer_release(int index, std::size_t size)
{
    const auto now = std::chrono::steady_clock::now();
    if (now - last_release_log_ < std::chrono::seconds(1))
    {
        return;
    }
    last_release_log_ = now;
    log::line("ffmpeg: video buffer released index=%d size=%zu pool=%zu free=%zu", index, size,
              video_buffer_count_, video_free_count_);
}

void FfmpegPlayer::clear_video_pool()
{
    for (VideoBuffer &slot : video_buffers_)
    {
        slot.bytes.reset();
        slot.size = 0;
    }
    video_buffer_count_ = 0;
    video_free_count_ = 0;
}

void FfmpegPlayer::pump_video(int budget)
{
    if (video_.format == nullptr || video_.drained)
    {
        return;
    }
    // AV1 without dav1d (it failed and was closed): libavcodec's `av1` is a
    // hardware-only wrapper that crashes on the first packet, so the stream
    // stays ended, a seek included.
    if (av1_ == nullptr && video_.stream->codecpar->codec_id == AV_CODEC_ID_AV1)
    {
        video_.drained = true;
        return;
    }
    int work = 0;
    while (work < budget && !video_.drained && !fatal_.load())
    {
        if (out_of_time())
        {
            return;
        }
        // The queue is full: the decoder is ahead of the clock, so it holds.
        // The frames are already decoded and converted; running further would
        // only grow memory and the distance to the picture on screen.
        if (video_queue_full())
        {
            return;
        }
        const std::int64_t step_start_us = now_us();
        if (hardware_ != nullptr && video_.eof)
        {
            drain_hardware_video();
            ++progress_;
            ++work;
            continue;
        }
        if (av1_ != nullptr && av1_data_.sz > 0)
        {
            // The last packet is still partly with us: send the rest before
            // reading another one.
            std::string reason;
            if (!feed_av1(reason))
            {
                if (fatal_.load())
                    return;
                if (recover_av1(reason))
                {
                    ++work;
                    continue;
                }
                error_ = "av1: " + reason;
                log::line("ffmpeg: video stream ended (%s)", error_.c_str());
                close_av1_decoder();
                video_.drained = true;
                return;
            }
            ++work;
            if (av1_data_.sz > 0)
                return; // still waiting on the screen
            continue;
        }
        if (av1_ != nullptr && video_.eof)
        {
            std::string reason;
            if (!receive_av1_pictures(true, reason))
            {
                log::line("ffmpeg: av1 drain failed: %s", reason.c_str());
                close_av1_decoder();
                video_.drained = true;
            }
            ++progress_;
            ++work;
            continue;
        }

        const int received = hardware_ != nullptr || av1_ != nullptr
                                 ? AVERROR(EAGAIN)
                                 : avcodec_receive_frame(video_.codec, video_.frame);
        if (received == 0)
        {
            video_.consecutive_errors = 0;
            ++progress_;
            if (!drop_late_video(frame_pts(video_.frame)))
            {
                emit_video(video_.frame);
                note_decode_slow(now_us() - step_start_us);
            }
            av_frame_unref(video_.frame);
            ++work;
            continue;
        }
        if (out_of_memory(received))
            return;
        if (received == AVERROR_EOF)
        {
            video_.drained = true;
            log::line("ffmpeg: video stream ended (eof)");
            break;
        }
        if (received != AVERROR(EAGAIN))
        {
            // A cut short by close(), the interrupt or the budget is not a
            // decoder failure: the frame is received again next update().
            if (cancelled() || is_interrupt_error(received) || out_of_time())
            {
                return;
            }
            if (!note_stream_error(video_, "video", "decode", received))
            {
                video_.drained = true;
                log::line("ffmpeg: video stream ended (decode failed)");
                break;
            }
            ++work;
            continue;
        }
        if (video_.eof)
        {
            // Flushed already and still no frame: the stream is spent.
            video_.drained = true;
            break;
        }
        const int read = read_video_packet(video_.packet);
        if (out_of_memory(read))
            return;
        if (read >= 0)
        {
            video_.consecutive_errors = 0;
            video_.stalled_reads = 0; // a packet arrived: the host is alive
            ++progress_;
            if (video_.packet->stream_index == video_.stream_index)
            {
                const bool keyframe = (video_.packet->flags & AV_PKT_FLAG_KEY) != 0;
                if (wait_for_video_keyframe_ && !keyframe)
                {
                    av_packet_unref(video_.packet);
                    ++work;
                    continue;
                }
                if (wait_for_video_keyframe_ && hardware_ != nullptr)
                    hardware_start_pts_ = video_.packet->pts;
                wait_for_video_keyframe_ = false;
                if (av1_ != nullptr)
                {
                    std::string reason;
                    const bool decoded = decode_av1_packet(video_.packet, reason);
                    av_packet_unref(video_.packet);
                    if (decoded)
                    {
                        note_decode_slow(now_us() - step_start_us);
                        ++work;
                        continue;
                    }
                    if (fatal_.load())
                        return;
                    if (recover_av1(reason))
                    {
                        ++work;
                        continue;
                    }
                    // There is no other AV1 decoder to fall back to. Its memory
                    // goes back at once: an out-of-memory failure must not leave
                    // the heap exhausted for everything else.
                    error_ = "av1: " + reason;
                    log::line("ffmpeg: video stream ended (%s)", error_.c_str());
                    close_av1_decoder();
                    video_.drained = true;
                    return;
                }
                if (hardware_ != nullptr)
                {
                    std::string reason;
                    if (decode_hardware_packet(video_.packet, reason))
                    {
                        note_decode_slow(now_us() - step_start_us);
                        av_packet_unref(video_.packet);
                        ++work;
                        continue;
                    }
                    const bool retry_from_start = !hardware_picture_queued_;
                    fall_back_to_software(reason);
                    if (fatal_.load())
                    {
                        av_packet_unref(video_.packet);
                        return;
                    }
                    wait_for_video_keyframe_ = !keyframe;
                    if (wait_for_video_keyframe_)
                    {
                        av_packet_unref(video_.packet);
                        if (retry_from_start)
                            rewind_software_video();
                        ++work;
                        continue;
                    }
                }
                const int sent = avcodec_send_packet(video_.codec, video_.packet);
                if (out_of_memory(sent))
                {
                    av_packet_unref(video_.packet);
                    return;
                }
                if (sent < 0 && sent != AVERROR(EAGAIN))
                {
                    if (cancelled() || is_interrupt_error(sent) || out_of_time())
                    {
                        av_packet_unref(video_.packet);
                        return;
                    }
                    if (!note_stream_error(video_, "video", "send_packet", sent))
                    {
                        video_.eof = true;
                        avcodec_send_packet(video_.codec, nullptr);
                    }
                }
            }
            av_packet_unref(video_.packet);
            ++work;
            continue;
        }
        // The read failed. Only a real end of stream or a repeated hard failure
        // ends playback: a read cut by the interrupt (the update budget, the
        // open deadline or close()) is retried on the next update(). A cut read
        // that repeats without ever producing a packet is a dead stream, not a
        // slow one: it pins the frame thread for kInterruptGraceUs on every
        // update, so after kMaxStallReads in a row playback ends with the exact
        // reason instead of hanging at ~1 fps.
        if (read == AVERROR(EAGAIN))
        {
            av_packet_unref(video_.packet);
            break;
        }
        if (cancelled())
        {
            av_packet_unref(video_.packet);
            return;
        }
        if (is_interrupt_error(read) || out_of_time())
        {
            av_packet_unref(video_.packet);
            if (note_stalled_read(video_))
            {
                return;
            }
            error_ = "read stalled: no data for " + std::to_string(video_.stalled_reads) + " s";
            log::line("ffmpeg: video %s", error_.c_str());
            video_.drained = true; // update() turns this into ended_
            return;
        }
        if (read == AVERROR_EOF)
        {
            video_.eof = true;
            if (hardware_ == nullptr && av1_ == nullptr)
                avcodec_send_packet(video_.codec, nullptr);
            ++work;
            continue;
        }
        if (!note_stream_error(video_, "video", "read", read))
        {
            if (video_.avio && video_.avio->tls_failed())
                fatal_.store(&kVideoTlsError);
            video_.eof = true;
            if (hardware_ == nullptr && av1_ == nullptr)
                avcodec_send_packet(video_.codec, nullptr);
            log::line("ffmpeg: video stream ended (read failed)");
            ++work;
            continue;
        }
        av_packet_unref(video_.packet);
        break;
    }
}

void FfmpegPlayer::pump_audio(int budget)
{
    if (audio_.format == nullptr || audio_.drained)
    {
        return;
    }
    int work = 0;
    while (work < budget && !fatal_.load())
    {
        if (out_of_time())
        {
            return;
        }
        if (carry_frames_ > 0 && !flush_carry())
        {
            break;
        }
        if (sink_ != nullptr && sink_->buffered() >= static_cast<std::size_t>(kAudioCushionFrames))
        {
            break;
        }
        const int received = avcodec_receive_frame(audio_.codec, audio_.frame);
        if (out_of_memory(received))
            return;
        if (received == 0)
        {
            audio_.consecutive_errors = 0;
            ++audio_frames_decoded_;
            ++progress_;
            emit_audio(audio_.frame);
            av_frame_unref(audio_.frame);
            ++work;
            continue;
        }
        if (received == AVERROR_EOF)
        {
            tempo_flush();
            audio_.drained = true;
            log::line("ffmpeg: audio stream ended (eof) decoded=%llu written=%llu",
                      static_cast<unsigned long long>(audio_frames_decoded_),
                      static_cast<unsigned long long>(audio_frames_written_));
            break;
        }
        if (received != AVERROR(EAGAIN))
        {
            // The interrupt, the budget and close() are not decoder failures.
            if (cancelled() || is_interrupt_error(received) || out_of_time())
            {
                return;
            }
            if (!note_stream_error(audio_, "audio", "decode", received))
            {
                audio_.drained = true;
                log::line("ffmpeg: audio stream ended (decode failed)");
                break;
            }
            ++work;
            continue;
        }
        if (audio_.eof)
        {
            audio_.drained = true;
            break;
        }
        set_stage("audio read");
        const int read = av_read_frame(audio_.format, audio_.packet);
        set_stage("audio pump");
        if (out_of_memory(read))
            return;
        if (read >= 0)
        {
            audio_.consecutive_errors = 0;
            audio_.stalled_reads = 0; // a packet arrived: the host is alive
            ++progress_;
            if (audio_.packet->stream_index == audio_.stream_index)
            {
                const int sent = avcodec_send_packet(audio_.codec, audio_.packet);
                if (sent < 0 && sent != AVERROR(EAGAIN))
                {
                    if (out_of_memory(sent) || cancelled() || is_interrupt_error(sent) ||
                        out_of_time())
                    {
                        av_packet_unref(audio_.packet);
                        return;
                    }
                    if (!note_stream_error(audio_, "audio", "send_packet", sent))
                    {
                        audio_.eof = true;
                        avcodec_send_packet(audio_.codec, nullptr);
                    }
                }
            }
            av_packet_unref(audio_.packet);
            ++work;
            continue;
        }
        // The read failed. Only a real end of stream or a repeated hard failure
        // ends playback: a read cut by the interrupt (the update budget, the
        // open deadline or close()) is retried on the next update(). A cut read
        // that keeps producing nothing is a dead audio URL: it is dropped
        // instead of pinning the frame thread for kInterruptGraceUs on every
        // update. The picture can still play without sound.
        if (read == AVERROR(EAGAIN))
        {
            av_packet_unref(audio_.packet);
            break;
        }
        if (cancelled())
        {
            av_packet_unref(audio_.packet);
            return;
        }
        if (is_interrupt_error(read) || out_of_time())
        {
            av_packet_unref(audio_.packet);
            if (note_stalled_read(audio_))
            {
                return;
            }
            log::line("ffmpeg: audio read stalled: no data for %d s", audio_.stalled_reads);
            // The audio clock cannot be the master clock of a path that is
            // gone. The end of the audio path is turned into the wall-clock
            // fallback that video-only playback already uses by update(), one
            // place for every way the path can end; it anchors at the position
            // the audio clock had reached.
            audio_.drained = true;
            return;
        }
        if (read == AVERROR_EOF)
        {
            audio_.eof = true;
            avcodec_send_packet(audio_.codec, nullptr);
            ++work;
            continue;
        }
        if (!note_stream_error(audio_, "audio", "read", read))
        {
            if (audio_.avio && audio_.avio->tls_failed())
                fatal_.store(&kVideoTlsError);
            audio_.eof = true;
            avcodec_send_packet(audio_.codec, nullptr);
            log::line("ffmpeg: audio stream ended (read failed)");
            ++work;
            continue;
        }
        av_packet_unref(audio_.packet);
        break;
    }
}

double FfmpegPlayer::frame_pts(const AVFrame *frame) const
{
    std::int64_t timestamp = frame->best_effort_timestamp;
    if (timestamp == AV_NOPTS_VALUE)
    {
        timestamp = frame->pts;
    }
    if (timestamp == AV_NOPTS_VALUE || video_.stream == nullptr)
    {
        return frame_seen_ ? last_video_pts_ + 1.0 / 30.0 : 0.0;
    }
    return static_cast<double>(timestamp) * av_q2d(video_.stream->time_base);
}

double FfmpegPlayer::pts_seconds(std::int64_t timestamp) const
{
    if (timestamp == AV_NOPTS_VALUE || video_.stream == nullptr)
    {
        return frame_seen_ ? last_video_pts_ + video_interval_s_ : 0.0;
    }
    return static_cast<double>(timestamp) * av_q2d(video_.stream->time_base);
}

bool FfmpegPlayer::drop_late_video(double pts)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const double clock = clock_.load();
    if (!frame_seen_ || late_drop_run_ >= kMaxLateDropRun || !audio_active_ || clock <= 0.0 ||
        pts + kLateFrameToleranceS >= clock)
        return false;

    ++video_frames_dropped_;
    ++late_drop_run_;
    note_video_drop();
    return true;
}

bool FfmpegPlayer::emit_video(AVFrame *frame)
{
    const int width = frame->width;
    const int height = frame->height;
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    // NV12, and planar 4:2:0 (8-bit, or 10-bit taken to its top 8 bits) packed
    // into NV12: the renderer's YUV path, half the bytes of RGBA and no
    // swscale pass.
    const bool even = width % 2 == 0 && height % 2 == 0;
    const bool planar8 = frame->format == AV_PIX_FMT_YUV420P;
    const bool planar10 = frame->format == AV_PIX_FMT_YUV420P10LE;
    const bool nv12 = (frame->format == AV_PIX_FMT_NV12 || planar8 || planar10) && even;
    const std::size_t pixels = static_cast<std::size_t>(width) * height;
    const std::size_t size = nv12 ? pixels + pixels / 2 : pixels * 4;

    int target = -1;
    std::uint8_t *bytes = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        note_geometry(width, height, size, false);
        target = acquire_video_buffer(size);
        if (target < 0)
        {
            fatal_.store(&kVideoMemoryError);
            return false;
        }

        // Failure scenario: a pool slot smaller than the frame's
        // width*height*4 would let sws_scale write past it (height rows at
        // stride width*4), so the convert refuses to run unless the slot is
        // provably big enough. The pool sizes every slot from the frame itself
        // (see acquire_video_buffer), never from the stream's dimensions.
        if (static_cast<std::size_t>(target) >= video_buffer_count_ ||
            video_buffers_[target].size < size)
        {
            release_video_buffer(target);
            log::line("ffmpeg: video buffer %d too small for %dx%d (defect)", target, width,
                      height);
            error_ = "video buffer pool returned an undersized slot";
            return false;
        }
        bytes = video_buffers_[target].bytes.get();
    }

    // The slot is this thread's alone until it is queued: convert unlocked.
    bool converted = true;
    if (nv12 && planar10)
    {
        for (int row = 0; row < height; ++row)
        {
            const auto *source = reinterpret_cast<const std::uint16_t *>(
                frame->data[0] + static_cast<std::size_t>(row) * frame->linesize[0]);
            std::uint8_t *target = bytes + static_cast<std::size_t>(row) * width;
            for (int x = 0; x < width; ++x)
                target[x] = static_cast<std::uint8_t>(source[x] >> 2);
        }
        for (int row = 0; row < height / 2; ++row)
        {
            const auto *u = reinterpret_cast<const std::uint16_t *>(
                frame->data[1] + static_cast<std::size_t>(row) * frame->linesize[1]);
            const auto *v = reinterpret_cast<const std::uint16_t *>(
                frame->data[2] + static_cast<std::size_t>(row) * frame->linesize[2]);
            std::uint8_t *target = bytes + pixels + static_cast<std::size_t>(row) * width;
            for (int x = 0; x < width / 2; ++x)
            {
                target[2 * x] = static_cast<std::uint8_t>(u[x] >> 2);
                target[2 * x + 1] = static_cast<std::uint8_t>(v[x] >> 2);
            }
        }
    }
    else if (nv12 && planar8)
    {
        for (int row = 0; row < height; ++row)
            std::memcpy(bytes + static_cast<std::size_t>(row) * width,
                        frame->data[0] + static_cast<std::size_t>(row) * frame->linesize[0], width);
        for (int row = 0; row < height / 2; ++row)
        {
            const std::uint8_t *u =
                frame->data[1] + static_cast<std::size_t>(row) * frame->linesize[1];
            const std::uint8_t *v =
                frame->data[2] + static_cast<std::size_t>(row) * frame->linesize[2];
            std::uint8_t *target = bytes + pixels + static_cast<std::size_t>(row) * width;
            for (int x = 0; x < width / 2; ++x)
            {
                target[2 * x] = u[x];
                target[2 * x + 1] = v[x];
            }
        }
    }
    else if (nv12)
    {
        for (int row = 0; row < height; ++row)
            std::memcpy(bytes + static_cast<std::size_t>(row) * width,
                        frame->data[0] + static_cast<std::size_t>(row) * frame->linesize[0], width);
        for (int row = 0; row < height / 2; ++row)
            std::memcpy(bytes + pixels + static_cast<std::size_t>(row) * width,
                        frame->data[1] + static_cast<std::size_t>(row) * frame->linesize[1], width);
    }
    else
    {
        sws_ = sws_getCachedContext(sws_, width, height, static_cast<AVPixelFormat>(frame->format),
                                    width, height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr,
                                    nullptr);
        if (sws_ == nullptr)
        {
            error_ = "sws_getCachedContext failed";
            converted = false;
        }
        else
        {
            std::uint8_t *destination[4] = {bytes, nullptr, nullptr, nullptr};
            const int destination_stride[4] = {width * 4, 0, 0, 0};
            if (sws_scale(sws_, frame->data, frame->linesize, 0, height, destination,
                          destination_stride) != height)
            {
                error_ = "sws_scale did not produce the full picture";
                converted = false;
            }
        }
    }

    QueuedPicture picture;
    picture.buffer = target;
    picture.width = width;
    picture.height = height;
    picture.nv12 = nv12;
    picture.bt709 = frame->colorspace == AVCOL_SPC_BT709 ||
                    (frame->colorspace == AVCOL_SPC_UNSPECIFIED && width >= 1280);
    picture.full_range = frame->color_range == AVCOL_RANGE_JPEG;
    picture.pts = frame_pts(frame);

    std::lock_guard<std::mutex> lock(mutex_);
    if (!converted)
    {
        release_video_buffer(target);
        return false;
    }
    if (video_queue_.size() >= video_queue_depth_)
    {
        // Defensive: pump_video holds before the queue is full, but the open()
        // probe converts frames without that guard. Never grow past the bound.
        // It drops the picture due next, so it is named in yt.log.
        release_picture(video_queue_.front());
        video_queue_.pop();
        ++video_frames_dropped_;
        const auto now = std::chrono::steady_clock::now();
        if (now - last_overflow_log_ >= std::chrono::seconds(1))
        {
            last_overflow_log_ = now;
            log::line("ffmpeg: picture queue overflow, dropped the oldest (%llu dropped so far)",
                      static_cast<unsigned long long>(video_frames_dropped_));
        }
    }
    if (!video_queue_.push(picture))
    {
        // Proven unreachable: the guard above leaves room in the fixed queue
        // and video_queue_depth_ never exceeds its capacity.
        release_video_buffer(target);
        return false;
    }
    last_video_pts_ = picture.pts;
    if (!frame_seen_)
        log::line("ffmpeg: first frame %dx%d pts=%.2f", width, height, picture.pts);
    frame_seen_ = true;
    return true;
}

void FfmpegPlayer::note_geometry(int width, int height, std::size_t bytes, bool hardware)
{
    if (video_width_ == width && video_height_ == height && video_frame_bytes_ == bytes &&
        video_hardware_ == hardware)
        return;

    // A geometry change invalidates what is queued. The picture on screen is
    // kept: the renderer may be reading it, and it goes back to its pool or
    // decoder slot when the next one is presented. Pool slots of the old size
    // are reallocated on demand by acquire_video_buffer.
    log::line("ffmpeg: video resolution %dx%d -> %dx%d%s", video_width_, video_height_, width,
              height, hardware ? " (hardware, in place)" : "");
    while (!video_queue_.empty())
    {
        release_picture(video_queue_.front());
        video_queue_.pop();
    }
    video_width_ = width;
    video_height_ = height;
    video_frame_bytes_ = bytes;
    video_hardware_ = hardware;

    if (hardware)
    {
        // Hardware pictures take no pool memory; the decoder's slots bound
        // them, minus the ones Videodec2 needs for references and reorder.
        const int slots = hardware_ != nullptr ? hardware_->slot_count() : 0;
        const int usable = slots - kHardwareDecoderSlots - 1; // -1: on screen
        video_queue_depth_ =
            std::clamp<std::size_t>(usable > 0 ? static_cast<std::size_t>(usable) : 1u,
                                    kVideoMinQueueDepth, kVideoQueueDepth);
        log::line("ffmpeg: video queue depth %zu (decoder slots %d)", video_queue_depth_, slots);
        return;
    }

    // The pool is bounded by bytes, so the queue depth follows the picture
    // size: the picture on screen and the one being converted live outside
    // the queue, and the rest of the budget is this many queued pictures.
    const std::size_t headroom = bytes * kVideoPoolHeadroom;
    const std::size_t queue_budget =
        kVideoPoolBudgetBytes > headroom ? kVideoPoolBudgetBytes - headroom : 0u;
    video_queue_depth_ = std::clamp(queue_budget / bytes, kVideoMinQueueDepth, kVideoQueueDepth);
    log::line("ffmpeg: video queue depth %zu (%zu MB)", video_queue_depth_,
              bytes * (video_queue_depth_ + kVideoPoolHeadroom) / (1024u * 1024u));
}

void FfmpegPlayer::release_picture(QueuedPicture &picture)
{
    if (picture.buffer >= 0)
        release_video_buffer(picture.buffer);
    if (picture.decoder != nullptr && picture.slot >= 0)
        picture.decoder->release_picture(picture.slot);
    picture = QueuedPicture{};
}

void FfmpegPlayer::purge_retired_pictures()
{
    hui::ps5::HardwareDecoder *const retired = retired_hardware_.get();
    video_queue_.retain([retired](const QueuedPicture &picture)
                        { return picture.decoder != retired; });
    if (exposed_.decoder == retired)
    {
        // The renderer's copy (the texture) stays on screen until the next
        // picture; only the reference into the dying decoder goes.
        exposed_ = QueuedPicture{};
    }
}

int FfmpegPlayer::acquire_video_buffer(std::size_t size)
{
    while (video_free_count_ > 0)
    {
        const int index = video_free_buffers_[--video_free_count_];
        // Failure scenario: an index left in the free list from a pool that
        // has since shrunk (the resolution-change clear) would index past
        // video_buffers_; stale entries are dropped instead of used.
        if (index < 0 || static_cast<std::size_t>(index) >= video_buffer_count_)
        {
            continue;
        }
        VideoBuffer &slot = video_buffers_[static_cast<std::size_t>(index)];
        if (slot.size != size)
        {
            // nothrow new: an allocation that throws would std::terminate this
            // -fno-exceptions build, so report failure to the service.
            std::unique_ptr<std::uint8_t[]> fresh(new (std::nothrow) std::uint8_t[size]);
            if (fresh == nullptr)
            {
                video_free_buffers_[video_free_count_++] = index;
                return -1;
            }
            slot.bytes = std::move(fresh);
            slot.size = size;
        }
        note_buffer_acquire(index, size);
        return index;
    }
    if (video_buffer_count_ >= kVideoPoolSlots)
    {
        // Proven unreachable: the queue holds at most video_queue_depth_
        // pictures and only two live outside it. The frame is dropped rather
        // than handed a slot past the table.
        return -1;
    }
    VideoBuffer &slot = video_buffers_[video_buffer_count_];
    slot.bytes.reset(new (std::nothrow) std::uint8_t[size]);
    if (slot.bytes == nullptr)
    {
        return -1;
    }
    slot.size = size;
    const int index = static_cast<int>(video_buffer_count_++);
    note_buffer_acquire(index, size);
    return index;
}

void FfmpegPlayer::release_video_buffer(int index)
{
    if (index >= 0 && static_cast<std::size_t>(index) < video_buffer_count_ &&
        video_free_count_ < kVideoPoolSlots)
    {
        video_free_buffers_[video_free_count_++] = index;
        note_buffer_release(index, video_buffers_[index].size);
    }
}

bool FfmpegPlayer::present_due_picture()
{
    // Pictures the clock has already passed are stale: one that was queued
    // before its time and is still waiting when the time has gone is dropped,
    // not shown late. The run is capped so a decoder slower than real time
    // keeps advancing the picture instead of settling on a still frame.
    const double clock = clock_.load();
    while (!paused_ && !video_queue_.empty() && audio_active_ && clock > 0.0 &&
           late_drop_run_ < kMaxLateDropRun &&
           video_queue_.front().pts + kLateFrameToleranceS < clock)
    {
        ++video_frames_dropped_;
        ++late_drop_run_;
        release_picture(video_queue_.front());
        video_queue_.pop();
        note_video_drop();
    }
    if (video_queue_.empty())
    {
        return false;
    }
    const double rate = rate_.load();
    if (rate > 1.0 && picture_presented_ && !paused_)
    {
        // Above normal speed the decoder delivers more pictures than the
        // screen has frames: of those already due only the newest is shown,
        // so the picture stays on the clock instead of trailing it until the
        // late-drop tolerance catches up.
        std::array<double, kVideoQueueDepth> due_pts{};
        for (std::size_t index = 0; index < video_queue_.size(); ++index)
            due_pts[index] = video_queue_.slots[(video_queue_.head + index) % kVideoQueueDepth].pts;
        std::size_t skip = superseded_pictures(due_pts.data(), video_queue_.size(), clock, rate);
        while (skip-- > 0)
        {
            release_picture(video_queue_.front());
            video_queue_.pop();
            ++pictures_superseded_;
        }
    }

    const double pts = video_queue_.front().pts;
    // The first picture starts playback at once: there is no clock for it to
    // wait on yet. Afterwards the audio clock (or, video-only, the wall-clock
    // anchor taken below) decides when the next picture is due; while it is
    // ahead the picture is held, which is what keeps the video behind the
    // sound instead of racing ahead of it.
    const bool due = !picture_presented_ || pts <= clock;
    if (!due)
    {
        return false;
    }

    // The previous picture's upload finished on this thread before this call,
    // so its storage can go back now.
    release_picture(exposed_);
    exposed_ = video_queue_.front();
    exposed_pts_ = pts;
    video_queue_.pop();
    picture_presented_ = true;
    late_drop_run_ = 0;

    if (!audio_active_ && !wall_anchor_)
    {
        // Video-only: the picture itself drives the clock from now on. The
        // anchor is taken when the picture is shown, not when it is decoded, so
        // a queue filled ahead of playback does not fast-forward the timeline.
        wall_anchor_ = true;
        wall_last_ = std::chrono::steady_clock::now();
        clock_ = pts;
    }
    return true;
}

void FfmpegPlayer::note_drift()
{
    const double rate = rate_.load();
    if (rate != 1.0 && picture_presented_ && !paused_)
    {
        // Once a second while not at normal speed: proves picture and sound
        // stay together (the plain drift line below only fires past 200 ms).
        const auto now = std::chrono::steady_clock::now();
        if (now - last_rate_log_ >= std::chrono::seconds(1))
        {
            last_rate_log_ = now;
            log::line("playback: speed %.2fx clock %.2fs picture %+d ms superseded=%llu "
                      "dropped=%llu",
                      rate, clock_.load(),
                      static_cast<int>((exposed_pts_ - clock_.load()) * 1000.0),
                      static_cast<unsigned long long>(pictures_superseded_),
                      static_cast<unsigned long long>(video_frames_dropped_));
        }
    }
    if (!audio_active_ || !picture_presented_)
    {
        return;
    }
    // Positive means the picture on screen is ahead of the sound.
    const double drift = exposed_pts_ - clock_.load();
    if (drift > -kDriftLogS && drift < kDriftLogS)
    {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - last_drift_log_ < std::chrono::seconds(1))
    {
        return;
    }
    last_drift_log_ = now;
    log::line("ffmpeg: a/v drift %d ms", static_cast<int>(drift * 1000.0));
}

void FfmpegPlayer::emit_audio(AVFrame *frame)
{
    if (swr_ == nullptr || sink_ == nullptr || frame->nb_samples <= 0)
    {
        note_audio_silence("swr, sink or decoded frame missing");
        return;
    }
    int in_rate = frame->sample_rate;
    if (in_rate <= 0 && audio_.codec != nullptr)
    {
        in_rate = audio_.codec->sample_rate;
    }
    if (in_rate <= 0)
    {
        in_rate = kOutputRate;
    }

    const std::int64_t delay = swr_get_delay(swr_, in_rate);
    const int capacity = static_cast<int>(
        av_rescale_rnd(delay + frame->nb_samples, kOutputRate, in_rate, AV_ROUND_UP));
    if (capacity <= 0)
    {
        note_audio_silence("resampler capacity is zero");
        return;
    }
    const std::size_t needed = static_cast<std::size_t>(capacity) * 2u * sizeof(float);
    if (audio_scratch_size_ < needed)
    {
        std::unique_ptr<std::uint8_t[]> fresh(new (std::nothrow) std::uint8_t[needed]);
        if (fresh == nullptr)
        {
            fatal_.store(&kVideoMemoryError);
            return;
        }
        audio_scratch_ = std::move(fresh);
        audio_scratch_size_ = needed;
    }

    std::uint8_t *out[1] = {audio_scratch_.get()};
    const std::uint8_t *const *in =
        frame->extended_data != nullptr ? frame->extended_data : frame->data;
    const int converted = swr_convert(swr_, out, capacity, in, frame->nb_samples);
    if (converted <= 0)
    {
        note_audio_silence("resampler produced no frames");
        return;
    }
    if (tempo_graph_ != nullptr)
    {
        tempo_feed(reinterpret_cast<const float *>(audio_scratch_.get()),
                   static_cast<std::size_t>(converted));
        return;
    }
    push_audio(reinterpret_cast<const float *>(audio_scratch_.get()),
               static_cast<std::size_t>(converted));
}

void FfmpegPlayer::push_audio(const float *stereo, std::size_t frames)
{
    if (frames == 0)
    {
        return;
    }
    if (carry_frames_ > 0)
    {
        flush_carry();
    }

    std::size_t written = 0;
    if (sink_ != nullptr)
    {
        written = sink_->write(stereo, frames);
    }
    else
    {
        note_audio_silence("no sink to write to");
    }
    audio_frames_written_.fetch_add(written);
    if (!audio_first_write_logged_)
    {
        // The one line that proves the decoded audio really reaches the sink;
        // "nothing is audible" then has to come from after this point.
        audio_first_write_logged_ = true;
        log::line("ffmpeg: audio sink write %zu/%zu frames buffered=%zu", written, frames,
                  static_cast<std::size_t>(sink_ != nullptr ? sink_->buffered() : 0u));
    }
    if (written >= frames)
    {
        return;
    }
    note_audio_silence("sink accepted only part of the decoded audio");

    const std::size_t rest = frames - written;
    if (carry_frames_ + rest > kMaxCarryFrames && carry_frames_ > 0)
    {
        std::size_t drop = carry_frames_ + rest - kMaxCarryFrames;
        if (drop > carry_frames_)
        {
            drop = carry_frames_;
        }
        std::memmove(carry_.get(), carry_.get() + drop * 2,
                     (carry_frames_ - drop) * 2 * sizeof(float));
        carry_frames_ -= drop;
    }
    const std::size_t offset = carry_frames_ * 2;
    if (carry_capacity_ < offset + rest * 2)
    {
        std::unique_ptr<float[]> fresh(new (std::nothrow) float[offset + rest * 2]);
        if (fresh == nullptr)
        {
            fatal_.store(&kVideoMemoryError);
            return;
        }
        if (carry_frames_ > 0)
        {
            std::memcpy(fresh.get(), carry_.get(), carry_frames_ * 2 * sizeof(float));
        }
        carry_ = std::move(fresh);
        carry_capacity_ = offset + rest * 2;
    }
    std::memcpy(carry_.get() + offset, stereo + written * 2, rest * 2 * sizeof(float));
    carry_frames_ += rest;
}

bool FfmpegPlayer::flush_carry()
{
    if (carry_frames_ == 0)
    {
        return true;
    }
    if (sink_ == nullptr)
    {
        note_audio_silence("no sink to drain the carry buffer");
        carry_frames_ = 0;
        return true;
    }
    const std::size_t written = sink_->write(carry_.get(), carry_frames_);
    audio_frames_written_.fetch_add(written);
    if (written >= carry_frames_)
    {
        carry_frames_ = 0;
        return true;
    }
    if (written > 0)
    {
        std::memmove(carry_.get(), carry_.get() + written * 2,
                     (carry_frames_ - written) * 2 * sizeof(float));
        carry_frames_ -= written;
    }
    return false;
}

void FfmpegPlayer::update_clock()
{
    const auto now = std::chrono::steady_clock::now();
    if (audio_active_ && sink_ != nullptr)
    {
        // Output frames to media time: at a speed other than 1.0 each output
        // second holds `rate` media seconds, segment by segment.
        clock_ = segment_clock_.media_at(played_frames());
    }
    else if (wall_anchor_)
    {
        // A hitch must not fast-forward the timeline (capped at 0.5 s wall).
        const double elapsed = std::chrono::duration<double>(now - wall_last_).count();
        const double advance = wall_clock_advance(elapsed, rate_.load());
        if (advance > 0.0)
        {
            clock_.store(clock_.load() + advance);
        }
    }
    wall_last_ = now;
}

std::uint64_t FfmpegPlayer::played_frames()
{
    // written and buffered are read at different moments: a write in between
    // would make the count dip, and the clock must never run backwards.
    const std::uint64_t written = audio_frames_written_.load();
    const std::uint64_t buffered = sink_ != nullptr ? sink_->buffered() : 0u;
    const std::uint64_t played = written > buffered ? written - buffered : 0u;
    if (played > last_played_)
        last_played_ = played;
    return last_played_;
}

VideoFrameView FfmpegPlayer::poll_frame()
{
    // The one place a picture goes on screen: present_due_picture() drops what
    // the clock has passed, shows what is due and holds while the queue is
    // ahead. poll_frame() is called every rendered frame, so this runs on the
    // frame thread at display rate.
    std::unique_ptr<hui::ps5::HardwareDecoder> retired;
    VideoFrameView view;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (retired_hardware_ != nullptr)
        {
            purge_retired_pictures();
            retired = std::move(retired_hardware_);
        }
        const bool presented = present_due_picture();
        note_drift();

        const QueuedPicture &picture = exposed_;
        if (picture.decoder != nullptr && picture.y != nullptr)
        {
            // Hardware: the planes are read in place from the decoder slot,
            // which stays ours until the next picture is presented.
            view.y = picture.y;
            view.uv = picture.uv;
            view.pitch = picture.pitch;
        }
        else if (picture.buffer >= 0 &&
                 static_cast<std::size_t>(picture.buffer) < video_buffer_count_ &&
                 video_buffers_[picture.buffer].bytes != nullptr)
        {
            // Failure scenario: an index that outlived a pool clear would
            // index past video_buffers_, so it is bounds-checked before use.
            std::uint8_t *const bytes = video_buffers_[picture.buffer].bytes.get();
            if (picture.nv12)
            {
                view.y = bytes;
                view.uv = bytes + static_cast<std::size_t>(picture.width) * picture.height;
                view.pitch = picture.width;
            }
            else
                view.rgba = bytes;
        }
        if (view.y != nullptr || view.rgba != nullptr)
        {
            view.bt709 = picture.bt709;
            view.full_range = picture.full_range;
            view.width = picture.width;
            view.height = picture.height;
            view.pts = exposed_pts_;
            view.fresh = presented;
        }
    }
    // Deleting a decoder unmaps its memory; nothing above refers to it now.
    retired.reset();
    return view;
}

void FfmpegPlayer::seek(double seconds)
{
    if (!running_)
    {
        return;
    }
    if (seconds < 0.0)
    {
        seconds = 0.0;
    }
    // Ask the worker to leave its current read or decode, then own every
    // demuxer and decoder until the seek is done.
    preempt_.store(true);
    std::lock_guard<std::mutex> decode_lock(decode_mutex_);
    preempt_.store(false);
    const std::int64_t timestamp =
        static_cast<std::int64_t>(seconds * static_cast<double>(AV_TIME_BASE));
    const auto seek_stream = [this, timestamp](AVFormatContext *format)
    {
        update_deadline_us_.store(now_us() + kUpdateBudgetUs);
        const int result =
            avformat_seek_file(format, -1, INT64_MIN, timestamp, INT64_MAX, AVSEEK_FLAG_BACKWARD);
        update_deadline_us_.store(0);
        return result;
    };

    if (video_.format != nullptr)
    {
        hold_reader();
        const int result = seek_stream(video_.format);
        resume_reader();
        if (result < 0)
        {
            if (video_.avio && video_.avio->tls_failed())
                fatal_.store(&kVideoTlsError);
            log::line("ffmpeg: video seek failed: %s", av_error(result).c_str());
            return;
        }
        if (hardware_ != nullptr)
        {
            std::string reason;
            if (!hardware_->reset(&reason))
                fall_back_to_software(reason);
            else
                av_bsf_flush(annex_b_);
            hardware_pts_count_ = 0;
            hardware_picture_queued_ = false;
            hardware_start_pts_ = AV_NOPTS_VALUE;
            wait_for_video_keyframe_ = true;
        }
        if (av1_ != nullptr)
        {
            dav1d_data_unref(&av1_data_);
            dav1d_flush(av1_);
            wait_for_video_keyframe_ = true;
        }
        avcodec_flush_buffers(video_.codec);
        video_.eof = false;
        video_.drained = false;
    }
    if (audio_.format != nullptr)
    {
        const int result = seek_stream(audio_.format);
        audio_active_ = result >= 0;
        if (!audio_active_)
        {
            if (audio_.avio && audio_.avio->tls_failed())
                fatal_.store(&kVideoTlsError);
            log::line("ffmpeg: audio seek failed: %s", av_error(result).c_str());
        }
        avcodec_flush_buffers(audio_.codec);
        audio_.eof = false;
        audio_.drained = false;
    }
    if (sws_ != nullptr)
    {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    if (swr_ != nullptr)
    {
        swr_close(swr_);
        swr_init(swr_);
    }
    // The tempo graph holds a few milliseconds of the old position: a fresh
    // one starts clean at the new position.
    if (tempo_graph_ != nullptr && !build_tempo(rate_.load()))
        rate_.store(1.0);

    carry_frames_ = 0;
    audio_frames_written_.store(0);
    last_played_ = 0;
    segment_clock_.reset(seconds, rate_.load());
    if (sink_ != nullptr)
    {
        sink_->drain();
    }

    std::size_t dropped = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        while (!video_queue_.empty())
        {
            release_picture(video_queue_.front());
            video_queue_.pop();
            ++dropped;
        }
        // seek() runs on the frame thread, so the renderer is done with the
        // picture on screen; its texture keeps showing until the next one.
        release_picture(exposed_);
        exposed_pts_ = kNoPts;
        picture_presented_ = false;
        late_drop_run_ = 0;
        last_video_pts_ = seconds;
    }
    // One line per seek: the clear is a risky transition and a crash right
    // after it must still be nameable in yt.log.
    log::line("ffmpeg: seek %.2fs cleared %zu queued pictures", seconds, dropped);
    video_drained_flag_.store(false);
    audio_drained_flag_.store(audio_.drained);
    clock_ = seconds;
    wall_anchor_ = true;
    wall_last_ = std::chrono::steady_clock::now();
    ended_ = false;
}

void FfmpegPlayer::set_paused(bool paused)
{
    if (paused == paused_)
    {
        return;
    }
    paused_ = paused;
    if (!paused_)
    {
        wall_last_ = std::chrono::steady_clock::now();
        if (audio_active_ && sink_ != nullptr)
        {
            // Resume where the clock stopped, whatever the sink did meanwhile.
            segment_clock_.rebase(clock_.load(), played_frames());
        }
    }
}

void FfmpegPlayer::set_playback_rate(double rate)
{
    rate = clamp_playback_rate(rate);
    if (!running_)
    {
        // Before open() (or after close()): the next open() builds the graph.
        rate_.store(rate);
        return;
    }
    if (rate == rate_.load())
        return;
    // Same handover as seek(): the worker leaves its pass, then the frame
    // thread owns the audio path for the change.
    preempt_.store(true);
    std::lock_guard<std::mutex> decode_lock(decode_mutex_);
    preempt_.store(false);
    apply_rate(rate);
}

void FfmpegPlayer::apply_rate(double rate)
{
    const double old_rate = rate_.load();
    if (rate == old_rate)
        return;
    std::size_t buffered = 0;
    if (audio_active_ && swr_ != nullptr && sink_ != nullptr)
    {
        // What the old graph still holds was stretched at the old rate and
        // goes to the sink first; the sink's buffered audio plays out at the
        // old rate too, and the clock switches at exactly that frame.
        tempo_flush();
        if (!build_tempo(rate))
        {
            rate = 1.0;
            log::line("playback: speed change failed, back to normal speed");
        }
        const std::uint64_t boundary = audio_frames_written_.load() + carry_frames_;
        segment_clock_.set_rate(rate, boundary);
        buffered = sink_->buffered() + carry_frames_;
    }
    rate_.store(rate);
    log::line("playback: speed %.2fx (was %.2fx) at %.2fs, %zu ms of audio at the old speed", rate,
              old_rate, clock_.load(), buffered * 1000u / kOutputRate);
}

void FfmpegPlayer::free_tempo()
{
    // The graph owns its filter contexts.
    avfilter_graph_free(&tempo_graph_);
    tempo_src_ = nullptr;
    tempo_sink_ = nullptr;
    tempo_pts_ = 0;
}

bool FfmpegPlayer::build_tempo(double rate)
{
    free_tempo();
    double factors[4];
    const std::size_t count = atempo_chain(rate, factors, 4);
    if (count == 0)
        return true; // 1.0: no filter at all

    const auto failed = [this, rate](const char *step, int code) -> bool
    {
        log::line("playback: tempo graph for %.2fx failed at %s: %s", rate, step,
                  av_error(code).c_str());
        free_tempo();
        return false;
    };
    tempo_graph_ = avfilter_graph_alloc();
    if (tempo_graph_ == nullptr)
        return failed("alloc", AVERROR(ENOMEM));
    // No slice-thread pool: atempo is cheap, and the graph runs on the decode
    // thread like the resampler.
    tempo_graph_->nb_threads = 1;
    tempo_graph_->thread_type = 0;
    if (tempo_frame_ == nullptr)
    {
        tempo_frame_ = av_frame_alloc();
        if (tempo_frame_ == nullptr)
            return failed("frame", AVERROR(ENOMEM));
    }

    char args[160];
    std::snprintf(args, sizeof(args),
                  "sample_rate=%d:sample_fmt=flt:channel_layout=stereo:time_base=1/%d", kOutputRate,
                  kOutputRate);
    int result = avfilter_graph_create_filter(&tempo_src_, &ff_asrc_abuffer, "in", args, nullptr,
                                              tempo_graph_);
    if (result < 0)
        return failed("abuffer", result);
    AVFilterContext *previous = tempo_src_;
    for (std::size_t index = 0; index < count; ++index)
    {
        AVFilterContext *tempo = nullptr;
        char name[16];
        char options[32];
        std::snprintf(name, sizeof(name), "atempo%zu", index);
        std::snprintf(options, sizeof(options), "tempo=%.6g", factors[index]);
        result = avfilter_graph_create_filter(&tempo, &ff_af_atempo, name, options, nullptr,
                                              tempo_graph_);
        if (result < 0)
            return failed("atempo", result);
        result = avfilter_link(previous, 0, tempo, 0);
        if (result < 0)
            return failed("link", result);
        previous = tempo;
    }
    // The sink must hand back exactly the sink's format: 48 kHz stereo float.
    AVFilterContext *format = nullptr;
    std::snprintf(args, sizeof(args), "sample_fmts=flt:sample_rates=%d:channel_layouts=stereo",
                  kOutputRate);
    result = avfilter_graph_create_filter(&format, &ff_af_aformat, "format", args, nullptr,
                                          tempo_graph_);
    if (result < 0)
        return failed("aformat", result);
    result = avfilter_link(previous, 0, format, 0);
    if (result < 0)
        return failed("link", result);
    result = avfilter_graph_create_filter(&tempo_sink_, &ff_asink_abuffer, "out", nullptr, nullptr,
                                          tempo_graph_);
    if (result < 0)
        return failed("abuffersink", result);
    result = avfilter_link(format, 0, tempo_sink_, 0);
    if (result < 0)
        return failed("link", result);
    result = avfilter_graph_config(tempo_graph_, nullptr);
    if (result < 0)
        return failed("config", result);
    tempo_pts_ = 0;
    log::line("playback: tempo graph %.2fx (%zu atempo)", rate, count);
    return true;
}

void FfmpegPlayer::tempo_feed(const float *stereo, std::size_t frames)
{
    AVFrame *frame = tempo_frame_;
    av_frame_unref(frame);
    frame->format = AV_SAMPLE_FMT_FLT;
    frame->sample_rate = kOutputRate;
    const AVChannelLayout stereo_layout = AV_CHANNEL_LAYOUT_STEREO;
    av_channel_layout_copy(&frame->ch_layout, &stereo_layout);
    frame->nb_samples = static_cast<int>(frames);
    if (av_frame_get_buffer(frame, 0) < 0)
    {
        fatal_.store(&kVideoMemoryError);
        av_frame_unref(frame);
        return;
    }
    std::memcpy(frame->data[0], stereo, frames * 2u * sizeof(float));
    frame->pts = tempo_pts_;
    tempo_pts_ += static_cast<std::int64_t>(frames);
    const int result = av_buffersrc_add_frame_flags(tempo_src_, frame, 0);
    av_frame_unref(frame);
    if (result < 0)
    {
        note_audio_silence("the tempo filter refused audio");
        return;
    }
    tempo_drain();
}

void FfmpegPlayer::tempo_drain()
{
    AVFrame *frame = tempo_frame_;
    while (av_buffersink_get_frame(tempo_sink_, frame) >= 0)
    {
        if (frame->nb_samples > 0 && frame->data[0] != nullptr)
            push_audio(reinterpret_cast<const float *>(frame->data[0]),
                       static_cast<std::size_t>(frame->nb_samples));
        av_frame_unref(frame);
    }
}

void FfmpegPlayer::tempo_flush()
{
    if (tempo_graph_ == nullptr || tempo_src_ == nullptr)
        return;
    if (av_buffersrc_add_frame_flags(tempo_src_, nullptr, 0) >= 0)
        tempo_drain();
}

double FfmpegPlayer::duration_s() const
{
    if (video_.stream != nullptr && video_.stream->duration != AV_NOPTS_VALUE)
    {
        return static_cast<double>(video_.stream->duration) * av_q2d(video_.stream->time_base);
    }
    if (video_.format != nullptr && video_.format->duration != AV_NOPTS_VALUE)
    {
        return static_cast<double>(video_.format->duration) / static_cast<double>(AV_TIME_BASE);
    }
    return 0.0;
}

double FfmpegPlayer::buffered_s() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    const double ahead = last_video_pts_ - clock_.load();
    return ahead > 0.0 ? ahead : 0.0;
}

void FfmpegPlayer::release_demuxer(Demuxer &demuxer)
{
    if (demuxer.packet != nullptr)
    {
        av_packet_free(&demuxer.packet);
    }
    if (demuxer.frame != nullptr)
    {
        av_frame_free(&demuxer.frame);
    }
    if (demuxer.codec != nullptr)
    {
        avcodec_free_context(&demuxer.codec);
    }
    if (demuxer.format != nullptr)
    {
        avformat_close_input(&demuxer.format);
    }
    demuxer.avio.reset();
    demuxer.stream = nullptr;
    demuxer.stream_index = -1;
    demuxer.eof = false;
    demuxer.drained = false;
    demuxer.consecutive_errors = 0;
    demuxer.stalled_reads = 0;
    demuxer.last_error_log = std::chrono::steady_clock::time_point{};
}

void FfmpegPlayer::release()
{
    abort_.store(true);
    // The worker owns the demuxers and decoders while it runs: stop it first
    // (abort_ cuts any read it is blocked in) so the rest is single-threaded.
    stop_worker();
    worker_failed_ = false;
    video_drained_flag_.store(false);
    audio_drained_flag_.store(false);
    clear_read_ahead();
    reader_status_ = 0;
    // Forget pictures before the decoders that hold them go away.
    video_queue_.clear();
    exposed_ = QueuedPicture{};
    if (swr_ != nullptr)
    {
        swr_free(&swr_);
    }
    free_tempo();
    av_frame_free(&tempo_frame_);
    if (sws_ != nullptr)
    {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    hardware_.reset();
    retired_hardware_.reset();
    close_av1_decoder();
    av_bsf_free(&annex_b_);
    av_packet_free(&hardware_packet_);
    hardware_pts_count_ = 0;
    hardware_picture_queued_ = false;
    hardware_start_pts_ = AV_NOPTS_VALUE;
    wait_for_video_keyframe_ = false;
    release_demuxer(video_);
    release_demuxer(audio_);

    video_queue_.clear();
    clear_video_pool();
    audio_scratch_.reset();
    audio_scratch_size_ = 0;
    carry_.reset();
    carry_capacity_ = 0;
    carry_frames_ = 0;

    sink_ = nullptr;
    running_ = false;
    paused_ = false;
    ended_ = false;
    audio_active_ = false;
    quality_.clear();

    exposed_pts_ = kNoPts;
    picture_presented_ = false;
    last_video_pts_ = 0.0;
    video_width_ = 0;
    video_height_ = 0;
    video_frame_bytes_ = 0;
    video_hardware_ = false;
    video_queue_depth_ = kVideoQueueDepth;
    frame_seen_ = false;

    audio_frames_written_.store(0);
    audio_frames_decoded_ = 0;
    // rate_ survives: the speed belongs to the session, not to one video.
    last_played_ = 0;
    segment_clock_.reset(0.0, rate_.load());
    pictures_superseded_ = 0;
    last_rate_log_ = std::chrono::steady_clock::time_point{};
    audio_first_write_logged_ = false;
    audio_silence_reason_.clear();
    last_audio_log_ = std::chrono::steady_clock::time_point{};

    video_interval_s_ = 1.0 / 30.0;
    video_frames_dropped_ = 0;
    late_drop_run_ = 0;
    last_decode_log_ = std::chrono::steady_clock::time_point{};
    last_drop_log_ = std::chrono::steady_clock::time_point{};
    last_drift_log_ = std::chrono::steady_clock::time_point{};
    last_acquire_log_ = std::chrono::steady_clock::time_point{};
    last_release_log_ = std::chrono::steady_clock::time_point{};

    clock_ = 0.0;
    wall_anchor_ = false;

    abort_.store(false);
    open_deadline_us_.store(0);
    update_deadline_us_.store(0);
    last_budget_log_ = std::chrono::steady_clock::time_point{};
}

} // namespace

namespace
{
// FFmpeg's warnings with the log's own time, next to the stage they belong to;
// on stderr they had neither. log::line() cuts links and tokens out. A broken
// stream warns once per packet, so a second only gets a handful of lines.
void ffmpeg_warning(void *context, int level, const char *format, va_list arguments)
{
    constexpr int kPerSecond = 12;
    static std::atomic<std::int64_t> second{0};
    static std::atomic<int> lines{0};
    if (level > AV_LOG_WARNING)
        return;
    const std::int64_t now = now_us() / 1'000'000;
    if (second.exchange(now) != now)
        lines.store(0);
    const int count = ++lines;
    if (count > kPerSecond)
        return;
    char text[512];
    int prefix = 1;
    av_log_format_line2(context, level, format, arguments, text, sizeof(text), &prefix);
    log::line("ffmpeg says: %s%s", text, count == kPerSecond ? " (more this second)" : "");
}
} // namespace

std::unique_ptr<Player> make_player()
{
    static const bool routed = []
    {
        av_log_set_callback(ffmpeg_warning);
        return true;
    }();
    (void)routed;
    return std::unique_ptr<Player>(new FfmpegPlayer());
}

} // namespace yt
