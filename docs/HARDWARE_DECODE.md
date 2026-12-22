# Hardware video decode (Videodec2) — status and path

This page records what is **proven** on the PS5, what is **built** in this app
and what is still missing for the full integration. It is deliberately
conservative: nothing counts as possible that has not run on a console.

## What is proven

The PS5 decodes video not on the shader cores but in the fixed-function block
**Videodec2**. Console-validated measurements are in the research project
[ps5-hardware-video-decoding-research](https://github.com/blackbearreloaded/ps5-hardware-video-decoding-research)
(H.264 High, HEVC Main/Main10, VP9 Profile 0/2; 1080p–4K; zero-copy of the
decoder surface into AGC; VP9 4K60 stable at 59.95 fps). **AV1 is not
established there** — there is no proof for AV1 so far, so it stays on
software (ffmpeg) with the resolution cap.

The ytps5 integration decodes 8-bit AVC and VP9 Profile 0 in hardware. The VP9
values come from [EVO-PLAYER-PS5](https://github.com/sainsaji/EVO-PLAYER-PS5),
which plays VP9 on Videodec2: codec tag `2382845`, profile 0, `max_level` 41 up to
1080p and 51 above, the surface padded to 64 (3840x2176 at 4K). Each packet goes
through `vp9_superframe_split`, and hidden frames (`show_frame = 0`) are decoded
for reference but never paired with a timestamp or shown. With **Decoding** set to
**Hardware**, VP9 is selected up to the **Maximum resolution** setting instead of
its 720p software ceiling; 10-bit VP9 (Profile 2, HDR) is skipped there because
it decodes to P010, which the renderer does not take yet.

## Experimental AVC playback

Set **Decoding** to **Hardware** in Settings, enable **AVC**, disable **VP9** and
**AV1**, then play a regular video with AVC available. The app keeps its usual
software setting as the default.

1. Confirm the picture and audio play, seek forward and backward, then open a
   second video to check that the decoder can be recreated.
2. While the app runs, retrieve
   `/mnt/sandbox/PPSA99350_000/download0/hui/dev/yt.log`. Look for
   `ffmpeg: hardware decode active (Videodec2 H.264, NV12 planes)` followed by a
   `ffmpeg: texture upload` line. The first line means a decoded picture passed
   conversion and entered the player queue. Verify the picture on screen.
3. If the app falls back, `ffmpeg: hardware decode unavailable` includes the
   failing stage. For an app crash or a hang, collect kernel log lines with
   `[YTV] videodec2`, including the import count and the last reported call.

The hardware-open path loads system module 207 before reading the decoder
addresses from the import GOT slots. The startup count is zero until that
load. After loading, the `videodec2 open` log reports the resolved count.

The player uses FFmpeg to convert MP4 access units to Annex B, then feeds them
to Videodec2 from its own decode thread, so a slow read or decode never costs a
display frame. The decode thread packs each NV12 picture out of its Videodec2
slot into the picture queue and returns the slot at once. The renderer uploads
the packed planes into an OpenGL texture buffer and converts them to RGB in the
image shader, honoring the stream's color matrix and range. Two shapes were
measured and rejected on ps5-opengl: uploading the slot in place (its padded
2048-byte rows make a texture buffer the driver refuses, so every draw is
rejected and the screen goes black) and per-plane glTexSubImage2D (each call
waits on the GPU, ~33 ms, a measured 28 fps). It tracks
surfaces that the decoder retains, pairs output with presentation timestamps,
resets on seek, and flushes delayed output at end of stream. Playback falls
back to software after a decoder or conversion error.

The CPU-readable frame pool and access-unit ring follow the approach in
[ProsperoWeb's implementation](https://github.com/kvaps/ProsperoWeb/blob/main/src/frontend/ps5/ps5_hwdec.cpp).
The original ytps5 session derives its ABI from EVO-PLAYER-PS5 and
ProsperoLight. This integration still needs a console run. The scope is
8-bit AVC with the existing stream selection rules, which favor AVC up to
1080p. VP9 and AV1 continue to decode in software.

## AV1 in software (libdav1d)

The console has no AV1 hardware path, and libavcodec's own `av1` decoder is a
hardware-only wrapper that crashes on the first frame without one (EVO-PLAYER-PS5
hit exactly that). AV1 therefore decodes in [dav1d](https://code.videolan.org/videolan/dav1d)
1.5.1 with 6 threads and **no frame threading** (`max_frame_delay` 1), its packets
bypassing libavcodec. Planar 4:2:0 output
(dav1d's, and libavcodec's software VP9/H.264) is packed into NV12 on the decode
thread, so every codec reaches the renderer the same way. AV1's software ceiling
is 1080p. In **Hardware** mode AV1 is chosen only when no AVC or VP9 stream is
left, and 10-bit AV1 is skipped like 10-bit VP9.

Building it: `prospero-meson setup build-ps5 dav1d-1.5.1 --prefix=$PWD/../dav1d
-Denable_tools=false -Denable_tests=false -Denable_examples=false -Dlogging=false
-Dbuildtype=release` in `.deps/dav1d-src`, then `ninja -C build-ps5 install`. The
app build then needs `-I.deps/dav1d/include` for `player_ffmpeg.cpp` and
`.deps/dav1d/lib/libdav1d.a` in the link group (`APP_INCLUDE_PATHS` /
`APP_STATIC_ARCHIVES` for `tools/build.sh`; `build/app.ninja` was edited by hand
in this checkout).

### AV1 stalls: what was wrong, and the test switches

An AV1 Short (`9edizyiVcuE`, 608x1080, a `show_existing_frame` unit every other
packet) froze picture and sound about 2 s in while the UI kept running. Two
faults stacked up:

- **The feed loop broke dav1d's protocol.** Every `dav1d_send_data` clears
  dav1d's drain flag, and only a `dav1d_get_picture` with that flag set waits for
  a frame in flight and reports its error. Sending again after each empty get
  therefore spun forever on a frame that failed, holding the decode lock, so
  closing the player then hung the app. `feed_av1` now follows the protocol
  libavcodec's libdav1d wrapper uses (after EAGAIN, take pictures out without
  sending in between), gives up after 64 rounds without progress, and a decode
  error mid-stream flushes dav1d and resumes at the next keyframe (at most 5 in
  10 s, then the video ends with the error).
- **dav1d's frame threading deadlocks on the console** with that stream: a frame
  never finishes. The same packets, dumped on the console, decode with frame
  threading on a PC (dav1d's CLI, and this player's own feed logic replayed
  against it, also pinned to 1-4 cores), so the fault is in how the frame threads
  run on the PS5. Measured on the console: 1 thread 1.4-2 ms/frame, 6 threads with
  frame delay 1 0.9 ms/frame, both at full rate with no stall; with frame delay 2
  it stalls. Hence `kDav1dFrameDelay = 1`.

A **stall watchdog** names any future hang: the decode thread records the call
it is in, and a pass running past 5 s logs `ffmpeg: decode thread stalled N s in
<call>` (`audio read`, `videodec2 decode`, `dav1d_get_picture`, ...), then
`decode thread running again`.

Test switches (files in the app folder, `/data/homebrew/PPSA99350/` over FTP, read
when a video opens; delete them afterwards):

- `fault_av1`: corrupts the 150th AV1 packet, to check recovery.
- `dump_av1`: writes the first 900 AV1 packets as received to
  `/download0/hui/dev/av1_dump.ivf`, decodable on a PC with dav1d's CLI.
- `dav1d_threads` containing `threads` or `threads frame_delay` (e.g. `1`,
  `6 1`): overrides the dav1d settings.

## Reference measurements from the decoder research

| Codec | Resolution | Software (today) | Hardware (proven) |
| --- | --- | --- | --- |
| H.264 | 1080p60 | holds | 2.27 ms decode, 60.00 fps |
| VP9 | 1080p60 | holds | 5.53 ms decode, 173 fps batch |
| VP9 | 4K60 | borderline | 59.95 fps stable, 16.7 ms AU→flip |
| HEVC | 4K60 | borderline | 60.36 fps, 5.46 ms decode |
| AV1 | any | software | no proof |

## Playback speed

At 2x the decoder has to produce twice as many pictures.
