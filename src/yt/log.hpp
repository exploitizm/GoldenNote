// youtube-tv - The app's own log file.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// On the console the standard streams are hard to reach, so the app keeps its
// own line log in the title's storage (/download0/hui/dev/yt.log), which a PC
// can read over FTP as
// /mnt/sandbox/PPSA99361_000/download0/hui/dev/yt.log while the app runs.
// Every stage of a video request writes one line, so "it hangs at loading"
// becomes a specific step.

#pragma once

#include <cstddef>
#include <string>

namespace yt::log
{

// Opens the file and, from then on, records a crash in it (see log.cpp). One
// that grew past its cap is kept as <name>.prev and a new one started. Empty
// path or a path that cannot be opened leaves the log silent.
void open(const char *path);
void close();
long long milliseconds();

// Names the calling thread in the crash record for as long as it lives: the
// first thing in a thread's entry function. `name` must be a string literal.
// With PREVIEW_STRESS or STACK_METER defined it also logs how much of the stack
// the thread used, unless `measure` is off (filling it delays the thread's start).
class ThreadRole
{
  public:
    explicit ThreadRole(const char *name, bool measure = true);
    ~ThreadRole();
    ThreadRole(const ThreadRole &) = delete;
    ThreadRole &operator=(const ThreadRole &) = delete;

  private:
    int slot_;
};

// One timestamped line. Safe from the frame thread and the worker thread.
void line(const char *format, ...) __attribute__((format(printf, 1, 2)));

bool enabled();

// Writes `body` to `name` beside the log file (overwriting it), so a raw
// answer can be read over FTP. Does nothing while the log is closed.
void dump(const char *name, const std::string &body);

// Date and time the running binary was compiled ("Oct 10 2026 18:31:02"):
// tells two builds of the same version apart in the log and on screen.
const char *build_stamp();

// The last lines this process wrote, newest last (at most `max`). The player
// screen shows them while a video is stuck, so a failure is visible on the
// television instead of only in the file.
std::size_t recent(std::string *lines, std::size_t max);

} // namespace yt::log
