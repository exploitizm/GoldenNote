// GoldenNote - Test build that previews songs by itself to look for crashes.
// Copyright (C) 2026 GoldenNote contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
//   make APP_DEFINITIONS=PREVIEW_STRESS=1
//
// Nothing of this is in a normal build. In the test build, opening Songs starts a
// tour of at most ten minutes through the player's real code: rest on a song,
// watch its preview or move on before the picture, open and leave setup, start a
// song, seek, go back. At least five seconds pass between two videos. A message
// counts the previews; the buttons still work, but are not needed.
//
// /app0/dev/preview_stress.txt may hold words that change one thing for the run:
//   hardware    prefer the hardware decoder (default, wins over software)
//   software    no hardware decoder, whatever the settings say
//   nocovers    no covers are loaded
//   frameseek   the first seek happens on the frame thread (as before T-036)
//   overlap     players close on the frame thread, so two can live at once
//   oldorder    the decode thread starts before the read-ahead thread: puts the
//               cause of T-040 back, to see the crash again on purpose

#pragma once

#if PREVIEW_STRESS
namespace karaoke
{
struct SongInfo;
}
namespace hui::app
{
struct Context;
struct SongVideo;
} // namespace hui::app

namespace hui::ps5::stress
{
struct Switches
{
    bool software = false, no_covers = false, frame_seek = false, overlap = false,
         old_order = false;
};
// Read once, at the first call from any thread.
const Switches &switches();

void decoder_opened();
void attach(app::Context &context);
// Called by SongPreview for every frame in the browser: the song to rest on
// (nullptr: none), in place of the one that has the focus.
const ::karaoke::SongInfo *song_to_preview(app::SongVideo &video, double now);
} // namespace hui::ps5::stress
#endif
