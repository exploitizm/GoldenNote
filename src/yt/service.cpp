// youtube-tv - The background service implementation.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One worker thread (1 MiB stack: console threads are never time-sliced and
// the default stack is small) owns every network call, the InnerTube client,
// the auth object and the player's start-up. The frame thread posts requests
// and reads snapshots; a snapshot is copied only when its revision changed.

#include "yt/service.hpp"

#include "core/save_file.hpp"
#include "yt/auth.hpp"
#include "yt/log.hpp"
#include "yt/playback_error.hpp"
#include "yt/codec.hpp"
#include "yt/decipher.hpp"
#include "yt/innertube.hpp"
#if PREVIEW_STRESS
#include "platform/ps5/preview_stress.hpp"
#endif

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <list>
#include <limits>
#include <mutex>
#include <thread>

namespace yt
{
namespace
{

constexpr std::size_t kWorkerStack = 1u << 20; // 1 MiB
constexpr int kLoginPollMs = 200;
// Limit format retries for decoder failures. HTTP refusals are handled separately.
constexpr int kFormatAttemptsPerClient = 3;

// pthread_create with an explicit stack; std::thread cannot size its stack.
bool spawn(pthread_t *thread, void *(*entry)(void *), void *argument)
{
    pthread_attr_t attributes;
    if (pthread_attr_init(&attributes) != 0)
        return false;
    pthread_attr_setstacksize(&attributes, kWorkerStack);
    const int created = pthread_create(thread, &attributes, entry, argument);
    pthread_attr_destroy(&attributes);
    return created == 0;
}

// select_video_format over the formats that have not failed to open yet. The
// retry inside one client answer must not pick the entry that just failed
// again, and a codec this build cannot open at all (AV1 without a decoder)
// must not be retried at another height either: both are excluded. The
// selector itself is unchanged; the returned pointer refers to *candidates,
// which therefore has to outlive it.
const Format *select_video_format_retry(const std::vector<Format> &formats,
                                        const CodecChoice &choice,
                                        const std::vector<int> &failed_itags,
                                        const std::vector<Codec> &failed_codecs,
                                        std::vector<Format> *candidates)
{
    if (failed_itags.empty() && failed_codecs.empty())
    {
        return select_video_format(formats, choice);
    }
    candidates->clear();
    candidates->reserve(formats.size());
    for (const Format &format : formats)
    {
        if (std::find(failed_itags.begin(), failed_itags.end(), format.itag) != failed_itags.end())
        {
            continue;
        }
        if (std::find(failed_codecs.begin(), failed_codecs.end(), format.codec) !=
            failed_codecs.end())
        {
            continue;
        }
        candidates->push_back(format);
    }
    return select_video_format(*candidates, choice);
}

// Observe the same written-minus-buffered count as the player's audio clock.
// The decoder writes here, never the real-time output thread.
struct Meter : AudioSink
{
    AudioSink *sink;
    std::atomic<std::size_t> written{0};
    // From the frame's close until the next open: a player that waits for the
    // worker to destroy it may still finish a pass, which must stay unheard.
    std::atomic<bool> closed{false};
    explicit Meter(AudioSink *output) : sink(output)
    {
    }
    std::size_t write(const float *data, std::size_t frames) override
    {
        if (closed.load())
            return frames;
        auto count = sink->write(data, frames);
        written += count;
        return count;
    }
    void drain() override
    {
        written = 0;
        sink->drain();
    }
    std::size_t buffered() const override
    {
        return sink->buffered();
    }
};

struct Answer
{
    bool asked = false;
    bool cached = false;
    std::shared_ptr<const VideoInfo> info;
    std::string error;
    bool account_unauthorized = false;
};

// References into a single resolution, in the order to try for playback.
struct Variant
{
    const VideoInfo &info;
    int index;
    bool cached;
};

struct Answers
{
    std::string id;
    std::vector<Answer> slots = std::vector<Answer>(InnerTube::player_client_count());
    long long expires = std::numeric_limits<long long>::max();

    // Both halves of an adaptive pair must still be usable. Never retain an
    // unbounded URL or assume the next song has the preview's format.
    void limit(const VideoInfo &info)
    {
        for (const auto &format : info.formats)
        {
            std::string_view url(format.url);
            auto pos = url.find("?expire=");
            if (pos == url.npos)
                pos = url.find("&expire=");
            if (pos == url.npos)
            {
                expires = 0;
                return;
            }
            url.remove_prefix(pos + 8);
            url = url.substr(0, url.find('&'));
            long long expiry = 0;
            auto end = url.data() + url.size();
            auto result = std::from_chars(url.data(), end, expiry);
            if (result.ec != std::errc{} || result.ptr != end)
                expiry = 0;
            expires = std::min(expires, expiry);
        }
    }
    bool valid() const
    {
        return expires != std::numeric_limits<long long>::max() &&
               expires > std::time(nullptr) + 120;
    }
};

} // namespace

long long VideoTiming::elapsed() const
{
    return log::milliseconds() - request;
}

void VideoTiming::summary(bool preview, long long picture, long long sound) const
{
    log::line(
        "start %s request=%lld start_ms=%lld requests=%d answers_ms=[%s] selected=%lld opened=%lld "
        "positioned=%lld picture=%lld sound=%lld",
        preview ? "preview" : "song", request, start, requests, answers.c_str(), selected, opened,
        positioned, picture, sound);
}

struct Service::Impl
{
    // ---- shared between the frame and the worker ----
    mutable std::mutex mutex;
    std::condition_variable wake;
    std::atomic<bool> quit{false}; // the sign-in wait reads it without the mutex

    // Requests. Values are overwritten by newer ones (latest wins).
    struct Job
    {
        bool visit = false;
        bool video = false;
        const std::string *recovery = nullptr;
        bool prepare = false;
        bool preview = false;
        long long requested = 0, started = 0;
        double start_s = 0;
        bool invalidate = false;
        std::string video_id;
        CodecChoice choice;
        std::uint64_t video_generation = 0;
        bool close_video = false;
        bool sign_in = false;
        bool cancel_sign_in = false;
        bool sign_out = false;
        bool refresh = false;
        bool import_token = false;
    } job;

    // What the frame asked for; the worker hands it to `tube` before a job.
    std::string content_region = "US";
    bool content_restricted = false;

    // Results.
    VideoView video;
    LoginView login;
    // Bumped by every new request and by the watchdog: a worker whose
    // generation is stale publishes nothing.
    std::uint64_t video_generation = 0;
    float video_wait_s = 0.0f;
    bool video_running = false;
    // The device flow runs on the worker; `login_running` tells the frame
    // thread that it is still in flight and `login_cancel` is the frame's
    // request to stop it (the job flags are consumed by the dispatch loop and
    // cannot be used for this: doing so aborted every sign-in after 200 ms).
    bool login_running = false;
    bool login_cancel = false;
    std::string preparing;
    std::string prepare_error;
    VideoTiming published;
    Meter audio;
    std::unique_ptr<Player> player;
    // Closed by the frame, destroyed by the worker before it opens anything: at
    // most one, as the frame only gets a new player once this one is gone.
    std::unique_ptr<Player> retired;
    bool signed_in = false;
    // Set when import_token_file() really restored a token from the install
    // folder and loaded it; taken once by the frame (take_token_restored) so
    // the restore message runs exactly then.
    bool token_restored = false;
    std::string last_error;

    // ---- worker-only ----
    std::string install_root;
    Auth auth;
    bool had_account = false; // a saved token was on disk at start (never changes)
    InnerTube tube;
    // One descrambler per Service, prepared once per player JS file and reused
    // across the client chain; descrambler_js_url keys that cache.
    Descrambler descrambler;
    std::string descrambler_js_url;
    // Setup and its matching Start are a single lookup. Only responses saved
    // from earlier playback belong to the cache, even when setup reuses them.
    std::list<Answers> cache;
    Answers prepared;
    VideoTiming preparation;
    std::uint64_t prepared_generation = 0;
    int preferred = -1;

    void invalidate()
    {
        cache.clear();
        prepared_generation = 0;
        prepared = {};
        preferred = -1;
    }
    pthread_t worker{};
    std::atomic<bool> running{false};

    Impl(std::string token_path, std::string install_root_path, AudioSink *sink)
        : audio(sink), install_root(std::move(install_root_path)), auth(std::move(token_path))
    {
        // The token file was read by Auth's constructor; the worker is not
        // running yet, so this read races nothing.
        had_account = auth.signed_in();
    }

    std::string bundled_token_path() const
    {
        return install_root.empty() ? std::string() : install_root + "/yt-token.json";
    }

    std::string sandbox_backup_path() const
    {
        return auth.token_path() + ".backup";
    }

    // Left in the save data by a sign-out: the install-folder copy of the
    // token may not be removable from inside the sandbox, and without this
    // the next start would quietly restore the account the player left.
    std::string signed_out_marker() const
    {
        return auth.token_path() + ".signedout";
    }

    // Every copy of the token goes; the marker (the account that was left)
    // stays until a new sign-in.
    void forget_account()
    {
        const std::string left = auth.token_json();
        auth.sign_out();
        for (const std::string &path : {bundled_token_path(), sandbox_backup_path()})
        {
            if (!path.empty())
                std::remove(path.c_str());
        }
        if (!left.empty())
            (void)hui::save::write_atomic(signed_out_marker(), left);
        log::line("login: signed out, saved copies removed");
    }

    void do_import_token()
    {
        if (auth.signed_in())
            return;

        const std::string path = bundled_token_path();
        if (path.empty())
            return;
        std::string data;
        if (!hui::save::read_file(path, &data, 64u << 10))
            return;
        // The account the player signed out of does not come back from a
        // copy that could not be removed; another account's file does.
        std::string left;
        if (hui::save::read_file(signed_out_marker(), &left, 64u << 10) && !left.empty())
        {
            Auth probe(std::string{});
            std::string ignored;
            if (probe.adopt_token_json(data, &ignored) && probe.token_json() == left)
            {
                log::line("login: %s holds the signed-out account; not restored", path.c_str());
                return;
            }
        }

        std::string error;
        if (!auth.adopt_token_json(data, &error))
        {
            std::lock_guard<std::mutex> lock(mutex);
            login.state = Load::failed;
            login.error = error;
            login.revision++;
            return;
        }
        // The flag goes up before the signed-in flip inside
        // refresh_token_locked(): the frame reads the one-shot flag in the
        // same frame it first sees signed_in() == true, and a frame that
        // catches the flip before the flag was published would consume it as
        // false and lose the "Account stored" toast.
        {
            std::lock_guard<std::mutex> lock(mutex);
            token_restored = true;
        }
        // A token that was adopted but never loaded (the server or the
        // network refused the exchange) is not a restore: no message, no
        // signed-in state.
        if (!refresh_token_locked())
        {
            std::lock_guard<std::mutex> lock(mutex);
            token_restored = false;
            return;
        }
        log::line("login: token restored from %s", path.c_str());
        std::lock_guard<std::mutex> lock(mutex);
        job.visit = true; // as the account, like every request after it
    }

    // One request for YouTube's Home page. Nothing shows the page: the answer
    // carries the visitor identity (visitorData) that InnerTube then sends with
    // every /player request, and a 401 says early that the token is no good.
    void do_visit()
    {
        FeedPage page;
        if (tube.home(&page) || tube.last_status() != 401)
            return;
        // A stale token: refresh once and retry.
        if (!refresh_token_locked() || tube.home(&page) || tube.last_status() != 401)
            return;
        // The server rejects the account token even after a refresh: end in the
        // signed-out state. Only a retry that ran and still came back with 401
        // says that: when the refresh itself failed, the verdict
        // refresh_token_locked() already made stands - a transport failure keeps
        // the token and the session and names the network problem, a rejected
        // grant was already signed out there with its reason.
        const std::string why = tube.last_error();
        log::line("login: token rejected (%s)", why.c_str());
        invalidate();
        tube.set_access_token({});
        std::lock_guard<std::mutex> lock(mutex);
        signed_in = false;
        last_error = why;
        login.revision++;
    }

    bool refresh_token_locked()
    {
        std::string error;
        if (!auth.refresh(&error))
        {
            std::lock_guard<std::mutex> lock(mutex);
            last_error = error;
            // The auth object drops a token the server rejects; with it gone
            // the account is signed out and the screens must say so. A
            // transport failure keeps the token and the session: the next
            // request reports the network error instead of telling the
            // player to sign in again.
            if (!auth.signed_in())
            {
                signed_in = false;
                invalidate();
                tube.set_access_token({});
                login.revision++;
            }
            return false;
        }
        invalidate();
        tube.set_access_token(auth.access_token());
        std::lock_guard<std::mutex> lock(mutex);
        signed_in = true;
        return true;
    }

    void cancel_login_now()
    {
        std::lock_guard<std::mutex> lock(mutex);
        login_cancel = true;
        if (!login_running && login.state != Load::idle)
        {
            login.state = Load::idle;
            login.error.clear();
            login.revision++;
        }
    }

    // Publishes a video failure, but only while this job is still the current
    // one: the watchdog may have thrown the request away in the meantime.
    bool fail_video(std::uint64_t generation, const std::string &reason)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (generation != video_generation)
            return false;
        video.state = Load::failed;
        video.error = reason;
        video.stage.clear();
        video_running = false;
        video.revision++;
        return true;
    }

    void set_stage(std::uint64_t generation, const char *stage)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (generation != video_generation)
            return;
        video.stage = stage;
        video.revision++;
    }

    // Prepares the descrambler for this answer's player JS, cached across the
    // client chain by JS URL. False leaves *error as the reason.
    bool ensure_descrambler(const VideoInfo &info, std::string *error)
    {
        if (info.player_js_url.empty())
        {
            *error = "no player JS URL in the answer";
            return false;
        }
        if (info.player_js_url == descrambler_js_url && descrambler.ready())
            return true;
        std::string reason;
        if (!descrambler.prepare(info.player_js_url, &reason))
        {
            descrambler_js_url.clear();
            *error = "player JS: " + reason;
            return false;
        }
        descrambler_js_url = info.player_js_url;
        log::line("video: descrambler ready js=%s", descrambler_js_url.c_str());
        return true;
    }

    // The directory the app may write to: the one that already holds the token
    // (/download0/hui on the console).
    std::string raw_dump_path() const
    {
        const std::string token = auth.token_path();
        const std::size_t slash = token.find_last_of('/');
        const std::string directory =
            slash == std::string::npos ? std::string() : token.substr(0, slash);
        return (directory.empty() ? std::string() : directory + "/") + "yt-player-last.json";
    }

    // Keeps the first client's untouched answer when nothing was usable, so a
    // SABR-only failure can be told apart on the console. Best effort: a failed
    // write is only a log line, never a playback failure.
    void keep_raw_answer(const std::vector<Variant> &variants)
    {
        if (variants.empty() || variants.front().info.raw_body.empty())
            return;
        const std::string path = raw_dump_path();
        const std::string error = hui::save::write_atomic(path, variants.front().info.raw_body);
        if (error.empty())
            log::line("video: raw player answer kept at %s", path.c_str());
        else
            log::line("video: raw player answer not kept: %s", error.c_str());
    }

    // Why nothing played, with the census of the first answer: the log and the
    // published error both carry the "no_stream (...)" text.
    std::string no_stream_reason(const std::vector<Variant> &variants, const CodecChoice &choice)
    {
        const VideoInfo &first = variants.front().info;
        // SABR-only answers carry no per-format URL at all (yt-dlp #12482):
        // name that cause instead of reporting an empty histogram.
        bool all_sabr = true;
        for (const auto &variant : variants)
        {
            if (!variant.info.sabr_only)
            {
                all_sabr = false;
                break;
            }
        }
        if (all_sabr && !first.census.empty())
            return "no_stream (SABR-only answers from every client: " + first.census + ")";
        const std::string summary = format_summary(first.formats);
        const std::size_t total = first.formats.size();
        std::size_t ciphered = 0;
        std::size_t enabled = 0;
        std::size_t in_cap = 0;
        std::size_t too_large = 0;
        for (const Format &format : first.formats)
        {
            if (format.ciphered)
                ++ciphered;
            // Mirror select_video_format: an enabled codec alone is not enough,
            // the format also needs a known height and to be inside the cap.
            if (!is_video_codec(format.codec) || !codec_enabled(choice, format.codec))
                continue;
            if (format.height <= 0)
                continue;
            ++enabled;
            if (choice.max_height <= 0 || format.height <= choice.max_height)
            {
                ++in_cap;
                if (exceeds_software_limit(format, choice))
                    ++too_large;
            }
        }
        std::string cause;
        if (total == 0)
            cause = "no formats in the client answer";
        else if (ciphered == total && !descrambler.ready())
            cause = "only ciphered formats and no player JS";
        else if (enabled == 0)
            cause = "all filtered by the codec switches";
        else if (in_cap == 0)
            cause = "all filtered by the height cap";
        else if (too_large == in_cap)
            return "no_stream (" + kSoftwareLimitError + ")";
        else
            cause = "the cipher could not be descrambled";
        return "no_stream (" + summary + "; " + cause + ")";
    }

    bool current(std::uint64_t generation)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return !quit && generation == video_generation;
    }

    // The frame owns a Player once playback starts. Keep that handle stable
    // while the service worker tears down the failed decoder and seeks a
    // smaller stream. No network reads or thread joins on the frame thread.
    struct RecoveringPlayer final : Player
    {
        Impl &service;
        std::unique_ptr<Player> active;
        const std::uint64_t generation;
        CodecChoice smaller;
        double position = 0, rate = 1;
        bool pause = false, retried = false, finished = false;
        const std::string *failure = nullptr;
        std::string other_error;

        RecoveringPlayer(Impl &owner, std::unique_ptr<Player> initial, const Job &work, int height)
            : service(owner), active(std::move(initial)), generation(work.video_generation),
              smaller(work.choice)
        {
            smaller.max_height = std::min(kSoftwareMaxHeight, height - 1);
        }

        void update() override
        {
            if (finished)
                return;
            if (!active)
            {
                std::lock_guard<std::mutex> lock(service.mutex);
                if (generation != service.video_generation || service.video.state == Load::failed)
                {
                    finished = true;
                    return;
                }
                if (service.video.state != Load::ready || !service.player)
                    return;
                active = std::move(service.player);
                failure = nullptr;
                active->set_paused(pause);
                active->set_playback_rate(rate);
            }
            active->update();
            // Sample the result here. A worker fault between update and
            // poll_frame must not leak out as an ordinary end of song.
            finished = active->ended();
            const auto &message = active->error();
            if (message.empty())
                return;
            if (message == kVideoMemoryError || message == kSoftwareLimitError)
            {
                failure = message == kVideoMemoryError ? &kVideoMemoryError : &kSoftwareLimitError;
                log::line("video: %s", failure->c_str());
                finished = true;
                if (!retried)
                {
                    position = active->clock_s();
                    std::lock_guard<std::mutex> lock(service.mutex);
                    if (generation != service.video_generation || service.quit)
                        return;
                    service.audio.closed = true;
                    service.player = std::move(active);
                    service.video.state = Load::loading;
                    service.video.revision++;
                    service.video_running = true;
                    service.video_wait_s = 0;
                    service.job.video = true;
                    service.job.video_generation = generation;
                    service.job.recovery = failure;
                    service.job.choice = smaller;
                    service.job.start_s = position;
                    service.job.requested = service.job.started = log::milliseconds();
                    service.wake.notify_all();
                    retried = true;
                    finished = false;
                }
            }
            else
            {
                other_error = message;
                finished = true;
            }
        }

        const std::string &error() const override
        {
            return finished && failure ? *failure : other_error;
        }
        bool ended() const override
        {
            return finished;
        }
        VideoFrameView poll_frame() override
        {
            return active ? active->poll_frame() : VideoFrameView{};
        }
        double clock_s() const override
        {
            return active ? active->clock_s() : position;
        }
        double buffered_s() const override
        {
            return active ? active->buffered_s() : 0;
        }
        double duration_s() const override
        {
            return active ? active->duration_s() : 0;
        }
        std::string quality_label() const override
        {
            return active ? active->quality_label() : "";
        }
        bool running() const override
        {
            return active ? active->running() : !finished;
        }
        bool paused() const override
        {
            return pause;
        }
        double playback_rate() const override
        {
            return rate;
        }
        void set_paused(bool value) override
        {
            pause = value;
            if (active)
                active->set_paused(value);
        }
        void set_playback_rate(double value) override
        {
            rate = value;
            if (active)
                active->set_playback_rate(value);
        }
        void seek(double seconds) override
        {
            if (active)
            {
                active->seek(seconds);
                finished = active->ended();
            }
        }
        void close() override
        {
            if (active)
                active->close();
            finished = true;
        }
        void set_decode_mode(DecodeMode mode) override
        {
            if (active)
                active->set_decode_mode(mode);
        }
        bool open(const std::string &video, const std::string &audio, AudioSink *sink) override
        {
            return active && active->open(video, audio, sink);
        }
    };

    struct Attempts
    {
        std::string first_error;
        int retry_height = 0;
        bool retried = false;
        bool any_format = false;
        bool incomplete_player = false;
        bool forbidden = false;
        bool refresh = false;
    };

    bool try_stream(const VideoInfo &info, const Job &work, VideoTiming &timing, Attempts &attempts,
                    bool refresh_on_refusal)
    {
        const auto generation = work.video_generation;
        auto choice = work.choice;
        if (!current(generation))
            return false;
        set_stage(generation, "Streams");
        // Another codec can help a decoder failure. Keep exclusions local to this answer.
        std::vector<int> failed_itags;
        std::vector<Codec> failed_codecs;
        std::vector<Format> candidates; // the copy select_video_format reads
        bool selected_any = false;

        for (int attempt = 0; attempt < kFormatAttemptsPerClient; ++attempt)
        {
            // A hardware open failure at 4K says nothing about the same codec
            // at 1080p. Allow one smaller open across all client answers.
            if (attempts.retried)
                return false;
            if (attempts.retry_height)
                choice.max_height = attempts.retry_height;
            const Format *video_format = select_video_format_retry(
                info.formats, choice, failed_itags, failed_codecs, &candidates);
            if (video_format == nullptr)
            {
                // Only the first selection speaks for the answer: when the
                // retries ran out of candidates the census was already
                // reported, and when nothing ever matched it still has to
                // be.
                if (!selected_any)
                {
                    if (info.sabr_only)
                    {
                        const std::string detail =
                            "SABR-only answer (YouTube serves this client no per-format URLs)";
                        log::line("video: try %s %s", info.client.c_str(), detail.c_str());
                    }
                    else
                    {
                        // Keep the old wording, plus the raw counts so
                        // yt.log shows what the client actually answered.
                        log::line("video: try %s no stream matches the codec switches (%s)",
                                  info.client.c_str(), info.census.c_str());
                    }
                }
                break;
            }
            selected_any = true;
            attempts.any_format = true;
            const Format *audio_format = select_audio_format(info.formats);
            log::line("video: selected client=%s itag=%d %dx%d %s audio=%d ciphered=%d",
                      info.client.c_str(), video_format->itag, video_format->width,
                      video_format->height, codec_label(video_format->codec),
                      audio_format != nullptr ? audio_format->itag : 0,
                      video_format->ciphered ? 1 : 0);
            if (audio_format != nullptr && !audio_format->audio_track.empty())
                log::line("video: audio track %s (%s)%s", audio_format->audio_track.c_str(),
                          audio_format->audio_track_name.c_str(),
                          audio_format->audio_default ? " default" : "");

            // A ciphered format arrives with its unsigned base URL; the
            // player JS has to descramble it before it plays. Without that
            // JS, or when descrambling fails, this client is an ordinary
            // failed attempt; the JS is per answer, so another format of
            // the same answer cannot help and the client is left alone.
            std::string video_url = video_format->url;
            std::string audio_url = audio_format != nullptr ? audio_format->url : std::string();
            if (video_format->ciphered || (audio_format != nullptr && audio_format->ciphered))
            {
                std::string cipher_error;
                if (!ensure_descrambler(info, &cipher_error))
                {
                    attempts.incomplete_player |= info.player_js_url.empty();
                    log::line("video: try %s cipher: %s", info.client.c_str(),
                              cipher_error.c_str());
                    break;
                }
                if (video_format->ciphered)
                {
                    video_url = descrambler.descramble(video_format->url, video_format->cipher_s,
                                                       video_format->cipher_sp, &cipher_error);
                    if (video_url.empty())
                    {
                        log::line("video: try %s descramble: %s", info.client.c_str(),
                                  cipher_error.c_str());
                        set_stage(generation, "Streams");
                        break;
                    }
                }
                if (audio_format != nullptr && audio_format->ciphered)
                {
                    audio_url = descrambler.descramble(audio_format->url, audio_format->cipher_s,
                                                       audio_format->cipher_sp, &cipher_error);
                    if (audio_url.empty())
                    {
                        // The picture can still play without sound.
                        log::line("video: audio descramble failed: %s", cipher_error.c_str());
                        audio_url.clear();
                    }
                }
            }

            if (!current(generation))
                return false;
            timing.selected = timing.elapsed();
            set_stage(generation, "Decoder");
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (generation != video_generation)
                    return false;
                audio.closed = false;
            }
            std::unique_ptr<Player> fresh = make_player();
            fresh->set_decode_mode(choice.decode);
            log::line("video: open begin client=%s", info.client.c_str());
            audio.written = 0;
            attempts.retried = attempts.retry_height != 0;
            const bool opened = fresh->open(video_url, audio_url, audio.sink ? &audio : nullptr);
            timing.opened = opened ? timing.elapsed() : -1;
            log::line("video: try %s itag=%d %dx%d -> %s", info.client.c_str(), video_format->itag,
                      video_format->width, video_format->height,
                      opened ? "ok" : fresh->error().c_str());
            if (!opened)
            {
                if (attempts.retried)
                    return false;
                if (fresh->error() == kSoftwareLimitError || fresh->error() == kVideoMemoryError)
                {
                    attempts.first_error = fresh->error();
                    attempts.retry_height =
                        std::clamp(video_format->height - 1, 1, kSoftwareMaxHeight);
                    continue;
                }
                if (is_http_forbidden(fresh->error()))
                {
                    attempts.forbidden = true;
                    cache.remove_if([&](const Answers &entry)
                                    { return entry.id == work.video_id; });
                    // Changing codecs cannot repair an access refusal. Only an
                    // older cache entry merits one refresh, never a fresh setup.
                    attempts.refresh = refresh_on_refusal;
                    attempts.first_error = fresh->error();
                    log::line("video: media refused request=%lld source=%s refresh=%d",
                              timing.request, refresh_on_refusal ? "cache" : "fresh",
                              attempts.refresh ? 1 : 0);
                    return false;
                }
                if (attempts.first_error.empty())
                    attempts.first_error = fresh->error();
                set_stage(generation, "Streams");
                // This itag, and the codec of a format this build cannot
                // open at all, are not tried again in this client.
                failed_itags.push_back(video_format->itag);
                failed_codecs.push_back(video_format->codec);
                continue;
            }

            // A seek can read from the network. No picture or decoder thread
            // belongs to the frame yet, so position before handing it over.
            if (!current(generation))
                return false;
            fresh->set_playback_rate(1);
            double position = work.start_s;
            if (work.preview && fresh->duration_s() > 0 && position >= fresh->duration_s())
                position = fresh->duration_s() * .25;
#if PREVIEW_STRESS
            if (hui::ps5::stress::switches().frame_seek)
                position = 0;
#endif
            if (position > 0)
            {
                set_stage(generation, "Positioning");
                fresh->seek(position);
                if (attempts.retried && (fresh->clock_s() != position || !fresh->error().empty()))
                {
                    log::line("video: could not resume smaller stream at %.2fs", position);
                    return false;
                }
            }
            timing.positioned = timing.elapsed();
            if (!attempts.retried && video_format->height > 1)
                fresh = std::make_unique<RecoveringPlayer>(*this, std::move(fresh), work,
                                                           video_format->height);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (generation != video_generation)
                    return false;
                published = timing;
                player = std::move(fresh);
                video.info = info;
                video.state = Load::ready;
                video.stage.clear();
                video_running = false;
                video.revision++;
            }

            log::line("video: playing via %s captions=%zu", info.client.c_str(),
                      info.captions.size());
            return true;
        }
        return false;
    }

    Answers lookup(const std::string &id)
    {
        cache.remove_if([](const Answers &entry) { return !entry.valid(); });
        for (const auto &entry : cache)
            if (entry.id == id)
                return entry;
        Answers empty;
        empty.id = id;
        return empty;
    }

    void remember(Answers answers)
    {
        cache.remove_if([&](const Answers &entry) { return entry.id == answers.id; });
        if (!answers.valid())
            return;
        for (auto &slot : answers.slots)
            slot.cached = slot.asked;
        cache.push_front(std::move(answers));
        if (cache.size() > 3)
            cache.pop_back();
    }

    void ask_client(Answers &answers, int index, VideoTiming &timing, const Job &work)
    {
        auto &slot = answers.slots[index];
        std::vector<VideoInfo> one;
        slot.asked = true;
        ++timing.requests;
        const char *name = "";
        PlayerDiagnostic diag;
        const auto begin = log::milliseconds();
        if (tube.player_variants(answers.id, &one, &slot.error, index, &name, &diag))
        {
            slot.info = std::make_shared<VideoInfo>(std::move(one.front()));
            answers.limit(*slot.info);
        }
        const long status = tube.last_status();
        slot.account_unauthorized = diag.account_request && status == 401;
        log::line("playback lookup request=%lld mode=%s attempt=%d slot=%d client=%s ms=%lld "
                  "http=%ld status=%s result=%s formats=%zu player_js=%d "
                  "ip=%s session=%s account_request=%d visitor_present=%d",
                  timing.request,
                  work.prepare   ? "setup"
                  : work.preview ? "preview"
                                 : "song",
                  timing.requests, index, name, log::milliseconds() - begin, status, diag.status,
                  diag.result, slot.info ? slot.info->formats.size() : std::size_t{0},
                  slot.info && !slot.info->player_js_url.empty() ? 1 : 0, diag.peer_family,
                  tube.signed_in() ? "signed_in" : "signed_out", diag.account_request ? 1 : 0,
                  diag.has_visitor ? 1 : 0);
        timing.answers +=
            std::to_string(index) + "-" + name + "@" + std::to_string(timing.elapsed()) + " ";
    }

    void do_video(const Job &work)
    {
        const auto generation = work.video_generation;
        if (!current(generation))
            return;
        VideoTiming timing;
        timing.request = work.requested;
        if (work.recovery)
        {
            // close_players has already freed the old pool. Reuse the same
            // answer and permit exactly one open, even for the same codec.
            VideoInfo info;
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (generation != video_generation)
                    return;
                info = std::move(video.info);
            }
            Attempts attempts;
            attempts.retry_height = work.choice.max_height;
            log::line("video: retry at %.2fs up to %dp", work.start_s, work.choice.max_height);
            if (!try_stream(info, work, timing, attempts, false) &&
                fail_video(generation, *work.recovery))
                log::line("video: no smaller stream could resume playback: %s",
                          work.recovery->c_str());
            return;
        }
        Answers answers = lookup(work.video_id);
        const bool joined = prepared_generation == generation;
        if (joined)
        {
            timing = std::move(preparation);
            if (prepared.valid() || prepared.expires == std::numeric_limits<long long>::max())
                answers = std::move(prepared);
        }
        prepared_generation = 0;
        prepared = {};
        if (!work.prepare)
        {
            timing.start = work.started - timing.request;
            set_stage(generation, "Player info");
        }
        tube.set_timeout(12);
        const int count = InnerTube::player_client_count();
        for (int pass = 0; pass < 2; ++pass)
        {
            Attempts attempts;
            std::vector<Variant> variants;
            std::string error;
            bool login_required = false;
            const int first = work.preview ? preferred : -1;
            bool retry = false;
            for (int step = 0; step < count; ++step)
            {
                if (!current(generation))
                    return;
                // Move the successful slot to the front without confusing the
                // two TVHTML5 clients, or changing the order for a song.
                int index = step;
                if (first >= 0 && step <= first)
                    index = step == 0 ? first : step - 1;
                auto &slot = answers.slots[index];
                if (!slot.asked)
                    ask_client(answers, index, timing, work);
                if (!current(generation))
                    return;
                if (!slot.info)
                {
                    login_required |= slot.error == "login_required";
                    error = slot.error;
                }
                else
                {
                    variants.push_back({*slot.info, index, slot.cached});
                    if (work.preview &&
                        try_stream(*slot.info, work, timing, attempts, slot.cached && pass == 0))
                    {
                        preferred = index;
                        if (!attempts.forbidden)
                            remember(std::move(answers));
                        return;
                    }
                }
                if (index == preferred && work.preview)
                    preferred = -1;
                if (attempts.refresh)
                {
                    retry = true;
                    break;
                }
            }
            if (!current(generation))
                return;
            if (!retry && !joined && variants.empty() && pass == 0 &&
                std::any_of(answers.slots.begin(), answers.slots.end(),
                            [](const Answer &answer) { return answer.account_unauthorized; }))
                retry = refresh_token_locked();
            if (!retry && work.prepare)
            {
                const std::string prep_err =
                    variants.empty()
                        ? (login_required ? std::string("login_required")
                                          : (error.empty() ? std::string("unavailable") : error))
                        : std::string();
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (generation == video_generation)
                        prepare_error = prep_err;
                }
                prepared = std::move(answers);
                prepared_generation = generation;
                preparation = std::move(timing);
                if (prep_err.empty())
                    log::line("setup answers ready requests=%d elapsed=%lld", preparation.requests,
                              preparation.elapsed());
                else
                    log::line("setup answers failed (%s) requests=%d elapsed=%lld",
                              prep_err == "login_required" ? "login_required" : "lookup_failed",
                              preparation.requests, preparation.elapsed());
                return;
            }
            if (!retry && !work.preview && !variants.empty())
            {
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (generation != video_generation)
                        return;
                    video.info = variants.front().info;
                }
                for (const auto &variant : variants)
                {
                    if (try_stream(variant.info, work, timing, attempts,
                                   variant.cached && pass == 0))
                    {
                        preferred = variant.index;
                        if (!attempts.forbidden)
                            remember(std::move(answers));
                        return;
                    }
                    if (attempts.refresh)
                    {
                        retry = true;
                        break;
                    }
                }
            }
            if (retry)
            {
                answers = {};
                answers.id = work.video_id;
                continue;
            }
            if (variants.empty())
                error = login_required ? "login_required" : error;
            else if (!attempts.any_format)
            {
                error = no_stream_reason(variants, work.choice);
                if (!variants.front().info.raw_body.empty())
                {
                    keep_raw_answer(variants);
                    error.insert(error.size() - 1, "; raw answer " + raw_dump_path());
                }
            }
            else if (attempts.first_error.empty() && attempts.incomplete_player)
                error = "incomplete_player";
            else
                error = attempts.first_error;
            const std::string final_error = error.empty() ? std::string("unavailable") : error;
            if (fail_video(generation, final_error))
            {
                log::line("video: failed (%s)", variants.empty() && !login_required
                                                    ? "lookup_failed"
                                                    : final_error.c_str());
                timing.summary(work.preview);
            }
            return;
        }
    }

    void finish_login(Load state, const std::string &error)
    {
        std::lock_guard<std::mutex> lock(mutex);
        login_running = false;
        login.state = state;
        login.error = error;
        login.revision++;
    }

    void do_login()
    {
        DeviceCode code = auth.begin();
        if (!code.ok())
        {
            finish_login(Load::failed, code.error);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            login.state = Load::loading;
            login.user_code = code.user_code;
            login.verification_url = code.verification_url;
            login.error.clear();
            login.revision++;
        }

        for (;;)
        {
            // Sleep in slices so a cancel is seen quickly.
            for (int waited = 0; waited < std::max(1, code.interval_s) * 1000;
                 waited += kLoginPollMs)
            {
                if (quit)
                    return;
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (login_cancel)
                    {
                        login_cancel = false;
                        login_running = false;
                        login.state = Load::idle;
                        login.error.clear();
                        login.revision++;
                        return;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(kLoginPollMs));
            }

            std::string error;
            const Poll poll = auth.poll(code, &error);
            if (poll == Poll::pending)
                continue;
            if (poll == Poll::slow_down)
            {
                code.interval_s += 5;
                continue;
            }
            if (poll == Poll::done)
            {
                invalidate();
                tube.set_access_token(auth.access_token());
                std::remove(signed_out_marker().c_str()); // signed in again
            }
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (poll == Poll::done)
                {
                    // A successful poll can race with New code. The app is
                    // returning to playback, so no replacement code is needed.
                    job.sign_in = false;
                    signed_in = true;
                }
            }
            log::line("login: poll -> %d (%s)", static_cast<int>(poll), error.c_str());
            finish_login(poll == Poll::done ? Load::ready : Load::failed,
                         poll == Poll::done ? std::string() : error);
            return;
        }
    }

    // Every player is opened, closed and destroyed on this thread, one at a
    // time: two connections, decoders or picture pools never live side by side,
    // and the joins and the decoder's teardown (30 to 400 ms) cost no frame.
    void close_players()
    {
        std::unique_ptr<Player> adopted, unclaimed;
        {
            std::lock_guard<std::mutex> lock(mutex);
            adopted = std::move(retired);
            unclaimed = std::move(player);
        }
        if (!adopted && !unclaimed)
            return;
        const long long begin = log::milliseconds();
        adopted.reset();
        unclaimed.reset();
        // What they left in the ring must not start the next video, or count as
        // its first sound.
        if (audio.sink != nullptr)
            audio.drain();
        log::line("video: player closed in %lld ms", log::milliseconds() - begin);
    }

    void loop()
    {
        for (;;)
        {
            Job taken;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [this] { return quit || any_request(); });
                if (quit)
                    return;
                taken = job;
                job = Job{};
                // Claim sign-in under the same lock that consumes the queue. There
                // must be no gap in which another request can start a second poll.
                if (taken.sign_in)
                {
                    login_running = true;
                    login_cancel = false;
                }
                tube.set_content(content_region, content_restricted);
            }

            // Before anything that can wait for the network.
            if (taken.close_video || taken.video)
                close_players();

            if (taken.invalidate)
                invalidate();
            if (taken.sign_out)
            {
                forget_account();
                invalidate();
                tube.set_access_token({});
                std::lock_guard<std::mutex> lock(mutex);
                signed_in = false;
                token_restored = false;
                login = LoginView{};
                login.revision++;
            }
            if (taken.cancel_sign_in)
            {
                // Sets the worker's cancel flag; a running flow stops on its
                // next slice, an idle one is answered directly.
                cancel_login_now();
            }
            if (taken.refresh)
                refresh_token_locked();
            if (taken.import_token)
                do_import_token();
            if (taken.close_video)
            {
                prepared = {};
                prepared_generation = 0;
            }
            if (taken.visit)
                do_visit();
            if (taken.video)
                do_video(taken);
            if (taken.sign_in)
                do_login();
        }
    }

    bool any_request()
    {
        return job.visit || job.video || job.close_video || job.sign_in || job.cancel_sign_in ||
               job.sign_out || job.refresh || job.import_token;
    }
};

Service::Service(std::string token_path, std::string install_root, AudioSink *audio)
    : impl_(std::make_unique<Impl>(std::move(token_path), std::move(install_root), audio))
{
}

Service::~Service()
{
    stop();
}

void Service::start()
{
    if (impl_->running.exchange(true))
        return;
    if (!spawn(
            &impl_->worker,
            [](void *argument) -> void *
            {
                const log::ThreadRole role("service");
                static_cast<Impl *>(argument)->loop();
                return nullptr;
            },
            impl_.get()))
    {
        impl_->running = false;
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->last_error = "worker thread failed";
    }
}

void Service::stop()
{
    if (!impl_->running.exchange(false))
        return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->quit = true;
    }
    impl_->wake.notify_all();
    pthread_join(impl_->worker, nullptr);
}

void Service::set_content(std::string region, bool restricted)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (region == impl_->content_region && restricted == impl_->content_restricted)
        return;
    impl_->job.invalidate = true;
    impl_->content_region = std::move(region);
    impl_->content_restricted = restricted;
    impl_->job.visit = true; // a fresh visit in the new region / mode
    impl_->wake.notify_all();
}

void Service::prepare_video(std::string video_id)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->preparing = video_id;
    impl_->prepare_error.clear();
    impl_->job.video_id = std::move(video_id);
    impl_->job.recovery = nullptr;
    impl_->job.video = true;
    impl_->job.prepare = true;
    impl_->job.preview = false;
    impl_->job.requested = log::milliseconds();
    impl_->job.video_generation = ++impl_->video_generation;
    impl_->wake.notify_all();
}

void Service::cancel_prepare()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->prepare_error.clear();
    if (impl_->preparing.empty())
        return;
    impl_->preparing.clear();
    impl_->job.video = false;
    ++impl_->video_generation;
    impl_->job.close_video = true;
    impl_->wake.notify_all();
}

void Service::request_video(std::string video_id, CodecChoice choice, bool preview, double start_s)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    // A player pressing Try again after a completed setup failure needs a fresh
    // request. Still join an in-flight preparation or one that succeeded.
    const bool join = !preview && !video_id.empty() && impl_->preparing == video_id &&
                      impl_->prepare_error.empty();
    impl_->prepare_error.clear();
    impl_->preparing.clear();
    if (!join)
        ++impl_->video_generation;
    impl_->job.started = log::milliseconds();
    impl_->job.start_s = start_s;
    if (!join || !impl_->job.prepare)
        impl_->job.requested = impl_->job.started;
    impl_->job.prepare = false;
    impl_->job.preview = preview;
    if (preview && (choice.max_height <= 0 || choice.max_height > 360))
        choice.max_height = 360;
    impl_->job.recovery = nullptr;
    impl_->job.video = true;
    impl_->job.video_id = std::move(video_id);
    impl_->job.choice = choice;
    impl_->job.video_generation = impl_->video_generation;
    impl_->video.state = Load::loading;
    impl_->video.stage = "Getting ready";
    impl_->video.error.clear();
    impl_->video.info = VideoInfo{};
    impl_->video.revision++;
    impl_->video_wait_s = 0.0f;
    impl_->video.waiting_s = 0.0f;
    impl_->video_running = true;
    impl_->wake.notify_all();
}

void Service::video_watchdog(float dt)
{
    VideoView current;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->video_running || impl_->video.state != Load::loading)
        {
            impl_->video_wait_s = 0.0f;
            return;
        }
        impl_->video_wait_s += dt;
        impl_->video.waiting_s = impl_->video_wait_s; // progress, no revision bump
        current = impl_->video;
    }

    // A request that neither arrives nor fails would leave the song on
    // "loading" forever: after 20 s the frame thread ends it and whatever
    // the worker reports later is dropped.
    if (impl_->video_wait_s > 20.0f)
    {
        yt::log::line("video: watchdog timeout after %.0f s (stage=%s)", impl_->video_wait_s,
                      current.stage.c_str());
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->video_generation++;
        impl_->video.state = Load::failed;
        impl_->video.error = "timeout";
        impl_->video.stage.clear();
        impl_->video_running = false;
        impl_->video.revision++;
        impl_->video_wait_s = 0.0f;
    }
}

void Service::request_close_video(std::unique_ptr<Player> adopted)
{
    // Silent and idle from here on, however long the worker is busy.
    if (adopted)
        adopted->set_paused(true);
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->audio.closed = true;
    if (adopted)
        impl_->retired = std::move(adopted);
    // Dropping the current video also abandons a worker that is still trying
    // clients: the bumped generation makes it stop before the next stream is
    // opened and keeps it from publishing the player afterwards.
    impl_->video_generation++;
    impl_->video_running = false;
    impl_->preparing.clear();
    impl_->job.video = false;
    impl_->video.state = Load::idle;
    impl_->video.revision++;
    impl_->job.close_video = true;
    impl_->wake.notify_all();
}

void Service::request_sign_in()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    // New code explicitly cancels before requesting a replacement. Keep the
    // cancellation visible to the old poll until the worker takes the new job.
    if (impl_->job.sign_in || (impl_->login_running && !impl_->login_cancel))
        return;
    impl_->job.sign_in = true;
    impl_->login.user_code.clear();
    impl_->login.verification_url.clear();
    log::line("login: requested");
    impl_->wake.notify_all();
}

void Service::cancel_sign_in()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->job.sign_in = false;
    impl_->login_cancel = true;
    if (!impl_->login_running && impl_->login.state != Load::idle)
    {
        // Nothing in flight: answer the frame right away.
        impl_->login.state = Load::idle;
        impl_->login.error.clear();
        impl_->login.revision++;
    }
    log::line("login: cancelled (running=%d)", impl_->login_running ? 1 : 0);
    impl_->wake.notify_all();
}

void Service::sign_out()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->job.sign_out = true;
    impl_->wake.notify_all();
}

void Service::import_token_file()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->job.import_token = true;
    impl_->wake.notify_all();
}

bool Service::take_token_restored()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const bool restored = impl_->token_restored;
    impl_->token_restored = false;
    return restored;
}

bool Service::export_token(std::string *where)
{
    std::string token;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        token = impl_->auth.token_json();
    }
    if (token.empty())
    {
        if (where != nullptr)
            *where = "not signed in";
        return false;
    }

    // The install folder first: it survives an uninstall or a wiped sandbox
    // and the user already copies files there. A sandboxed title usually
    // cannot write it, which is why the second copy exists.
    for (const std::string &path : {impl_->bundled_token_path(), impl_->sandbox_backup_path()})
    {
        if (path.empty())
            continue;
        if (hui::save::write_atomic(path, token).empty())
        {
            if (where != nullptr)
                *where = path;
            return true;
        }
    }
    if (where != nullptr)
        *where = impl_->install_root + "/yt-token.json";
    return false;
}

void Service::refresh_token()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->job.refresh = true;
    impl_->wake.notify_all();
}

std::uint64_t Service::video_revision() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->video.revision;
}

VideoView Service::video() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    VideoView view = impl_->video;
    view.info.formats.clear(); // the frame thread only needs the tags
    return view;
}

std::uint64_t Service::login_revision() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->login.revision;
}

LoginView Service::login() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->login;
}

void Service::inject_login(LoginView view)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    view.revision = impl_->login.revision + 1;
    impl_->login = std::move(view);
}

void Service::inject_signed_in(bool signed_in)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->signed_in != signed_in)
        impl_->job.invalidate = true;
    impl_->signed_in = signed_in;
}

void Service::inject_video(VideoView view, std::unique_ptr<Player> player)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    view.revision = impl_->video.revision + 1;
    impl_->video = std::move(view);
    impl_->player = std::move(player);
}

void Service::inject_prepare_error(std::string error)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->prepare_error = std::move(error);
}

std::string Service::prepare_error() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->prepare_error;
}

bool Service::audio_started() const
{
    return impl_->audio.sink && impl_->audio.written.load() > impl_->audio.buffered();
}

std::unique_ptr<Player> Service::take_player(VideoTiming *timing)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->video.state != Load::ready)
        return nullptr;
    if (timing)
        *timing = impl_->published;
    return std::move(impl_->player);
}

bool Service::has_saved_account() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->had_account || impl_->signed_in;
}

bool Service::signed_in() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->signed_in;
}

std::string Service::last_error() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->last_error;
}

} // namespace yt
