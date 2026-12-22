// youtube-tv - Phase-1 proof of the native AGC renderer.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The app renders through ps5-opengl. This is the first step of moving it to
// the console's own graphics library the way EVO-PLAYER-PS5 does: its AGC
// runtime (third_party/evo_agc) opens the display, and its batch draws one of
// this kit's DrawLists through the ui_sdf pipeline. It runs only when
// /app0/agc_proof (or /download0/hui/dev/agc_proof) exists, before anything
// opens EGL: the console
// panics on a second sceVideoOut open, so the two paths never share a run.

#pragma once

namespace hui::ps5
{

bool agc_proof_requested();
// Draws the proof screen until the app is closed. Returns only when the AGC
// runtime could not start (the caller then logs and parks).
void run_agc_proof();

} // namespace hui::ps5
