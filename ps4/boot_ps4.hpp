// GoldenNote - The PS4 version's log from its first instruction on, and the checks it makes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A test on a console costs the user time, so the log alone must tell what happened: a line
// before and after every step, on the disk before the next step can crash. Standard output and
// error go into the same file, as Piglet writes its own messages there (an idea from the PS4
// port of Ship of Harkinian). Nothing secret may be written here.

#pragma once

namespace hui::ps4::boot
{

// Opens the log, sends standard output there and makes the heap. Runs by itself before main()
// and before everything else of ours; a second call does nothing.
void start();

const char *log_path();
const char *root_dir();        // /data/GoldenNote or legacy /data/PS4Karoke
const char *data_root();       // settings, sign-in, scores, the song list
const char *songs_primary();   // primary song folder
const char *graphics_path();   // graphics.txt
const char *shader_skip_path(); // shader_skip.txt
bool data_writable();

// One line, written through to the disk.
void say(const char *format, ...) __attribute__((format(printf, 1, 2)));

// "-> name" before a step and "ok"/"FAILED" after it. The last name is kept for the notification.
void step(const char *name);
void step_ok(const char *details = nullptr);
void step_failed(const char *details);
const char *last_step();

// How much is free in each pool, and how full the heap is.
struct Memory
{
    unsigned long long direct_block = 0; // the largest free block
    unsigned long long flexible = 0;
};
Memory memory(const char *when);

// Is time measured rightly, do file sizes and folders come out right? Only lines in the log.
void check_console();
// A wait with a time limit; separately, because a wrong clock would make it wait for ever.
void check_timed_wait();

// The system's C library keeps Piglet's text in a buffer of its own.
void flush_system_output();

// Logs, shows a system notification and leaves. It calls nothing that could be what is broken.
[[noreturn]] void fail(const char *message);

} // namespace hui::ps4::boot
