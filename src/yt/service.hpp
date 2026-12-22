// youtube-tv - The background service: every network request and the video
// player's start-up run on one worker thread with a 1 MiB stack, so the frame
// never waits on TLS. The frame thread reads immutable snapshots.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "yt/player.hpp"
#include "yt/types.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace yt
{

struct VideoTiming
{
    // Absolute request time, then offsets in ms. -1 means unobserved.
    long long request = 0, start = 0, selected = -1, opened = -1, positioned = -1;
    int requests = 0;
    std::string answers;
    long long elapsed() const;
    void summary(bool preview, long long picture = -1, long long sound = -1) const;
};

struct VideoView
{
    Load state = Load::idle;
    VideoInfo info;
    std::string error;
    // What the pipeline is doing right now ("Player info", "Streams",
    // "Decoder"): the karaoke screen shows it instead of guessing.
    std::string stage;
    // Seconds the request has been waiting, for the progress line.
    float waiting_s = 0.0f;
    std::uint64_t revision = 0;
};

struct LoginView
{
    Load state = Load::idle; // loading = waiting for the player to confirm
    std::string user_code;
    std::string verification_url;
    std::string error;
    std::uint64_t revision = 0;
};

class Service
{
  public:
    // token_path is /download0/hui/auth.json on the console; install_root is
    // the folder the app was started from (/app0), where a backup copy of the
    // token is read from and written to when the sandbox allows it. audio is
    // the ring the video player feeds; it may be null (no sound).
    Service(std::string token_path, std::string install_root, AudioSink *audio);
    ~Service();
    Service(const Service &) = delete;
    Service &operator=(const Service &) = delete;

    void start();
    void stop();

    // ---- requests, called from the frame thread ----
    // The content region and restricted mode for every request after this
    // one.
    void set_content(std::string region, bool restricted);
    // Setup resolves only. A matching request joins it and opens on the worker.
    void prepare_video(std::string video_id);
    void cancel_prepare();
    void request_video(std::string video_id, CodecChoice choice, bool preview = false,
                       double start_s = 0);
    bool audio_started() const;
    // Also takes back the player the frame adopted: the worker closes it, off
    // the frame thread and before it opens another one.
    void request_close_video(std::unique_ptr<Player> adopted = nullptr);
    // Starts the device flow and then polls until it is answered.
    void request_sign_in();
    void cancel_sign_in();
    void sign_out();
    // Reads a token the user put in the install folder (yt-token.json) when
    // nothing is signed in yet. Runs on the worker like every other request.
    void import_token_file();
    // Writes a second copy of the refresh token so a wiped sandbox does not
    // cost the account. Returns false when no copy could be written; `where`
    // then names the path that failed.
    bool export_token(std::string *where);

    // ---- results, read from the frame thread ----
    std::uint64_t video_revision() const;
    VideoView video() const;
    // Reason the most recent prepare_video() failed across all clients, or empty.
    std::string prepare_error() const;
    // Abandons a video request that has been running too long: publishes a
    // failure and drops whatever the worker reports afterwards. Call it every
    // frame with the frame time.
    void video_watchdog(float dt);

    std::uint64_t login_revision() const;
    LoginView login() const;

    // The player the worker opened, if any. The caller takes ownership.
    std::unique_ptr<Player> take_player(VideoTiming *timing = nullptr);

    bool signed_in() const;
    // True when the app started with a saved account (or is signed in now):
    // known at once, before the first token refresh reaches the network, so
    // the app can decide whether to open on the sign-in screen.
    bool has_saved_account() const;
    // Loads the saved token once at startup and refreshes it in the background.
    void refresh_token();
    std::string last_error() const;
    // True once when import_token_file() really restored a token from the
    // install folder and loaded it (every request carries it now). Consumed on
    // read: the frame shows the restore message exactly then, never for a
    // token that was not restored and loaded.
    bool take_token_restored();

    // ---- offline helpers, used by the PC snapshot run and the console
    // validation tour: publish data without a worker thread ----
    void inject_login(LoginView view);
    void inject_signed_in(bool signed_in);
    void inject_video(VideoView view, std::unique_ptr<Player> player);
    void inject_prepare_error(std::string error);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yt
