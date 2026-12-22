# Native AGC renderer (replacing ps5-opengl)

The app renders through ps5-opengl (Mesa on the console's AGC). This page tracks
the move to drawing through the console's own graphics library directly, the
way [EVO-PLAYER-PS5](https://github.com/sainsaji/EVO-PLAYER-PS5) does, and what
is proven on hardware at each step.

## Why

- ps5-opengl's limits cost real work here: a texture buffer is capped at 2^20
  elements (every draw rejected, a black screen), and `glTexSubImage2D` waits on
  the GPU (~33 ms a call). EVO dropped it for a third reason: render-to-texture
  is synchronous with a full CPU surface copy.
- Owning AGC and VideoOut directly is what makes zero-copy video (sampling the
  Videodec2 slot in place) and HDR10 output possible.

## How EVO does it

`third_party/evo_agc/src/evo_agc_runtime.c` (vendored unchanged, GPL-3.0) owns
`sceAgc` and `sceVideoOut`: it allocates direct memory, opens the display at the
panel's resolution, builds command buffers by hand and flips. Shaders are
compiled offline: GLSL `.pipe` sources through AMD's `amdllpc` patched for the
PS5's gfx1013, then `tools/build_agc_pipes.py` derives every register into the
checked-in `third_party/evo_agc/shaders/*_pipe.h`. `hui_agc_batch.cpp` draws
this kit's `DrawList` through `ui_sdf.pipe`, the kit's SDF shader in LLPC form
(its instance layout matches `gfx::Instance` exactly).

## Phase 1 - proven on hardware (2026-11-28)

`src/platform/ps5/agc/agc_proof.cpp` opens the display through the runtime and
draws a DrawList (gradient, rounded and bordered rects, circle, ring, Google
Sans text) through EVO's batch. Console result: runtime up at 3840x2160 SDR,
`ui_sdf` and the other UI pipelines loaded, font atlas uploaded, every frame
submitted and flipped, **59.9 fps**, shapes and text on screen.

It runs only when the flag file exists, checked in `main()` before anything
opens EGL (a second `sceVideoOut` open panics the console):

- `/data/homebrew/PPSA99350/agc_proof` over FTP (the app sees `/app0/agc_proof`),
  switchable with the app closed; or `/download0/hui/dev/agc_proof`.
- The check uses `fopen`: the app's clean-room libc answered `access()` with
  "missing" for a file that was there.

Build plumbing (hand-added to `build/app.ninja`, since `tools/build.sh` is not
in this checkout): the `agc_cc` / `agc_cxx` rules for the vendored C runtime
(`-std=gnu11 -DEVO_TARGET_PS5=1`), the shims and the proof; the objects in the
lld link; and `tooling/stubs/libSceAgc.so` (built from `libSceAgc.c`: the
ps5-opengl stub's 20 names plus `sceAgcDcbDmaData`) in place of ps5-opengl's
stub in both link steps. `src/platform/ps5/agc/` holds the two shims the
runtime needs: `evo_boot_log` (to app.log and klog) and `evo_hw` (console model,
used only by EVO's upscaler).

## Phases 2 and 3 - the whole app on AGC (2026-11-29)

Built and deployed behind a flag. Verified on the console so far (3840x2160):

- Player with VP9 1440p60 (software): 60.4 pictures/s, staging copy 0.55 ms a
  picture, title, controls, progress bar and Up next correct over the video;
  speed changes fine.
- A console tour (`tour all`) of Home, guide, Search, Subscriptions, Settings
  and Get started: every picture matches the GL layout; 60 fps on every screen
  (its ~55 ms worst frames are the tour's own 4K scanout captures).
- Health: `ring_fail=0 tex_fail=0 dcb_full=0`, ring peak under 0.5 MB of the
  ~43 MB slot, at most ~25 draw calls a frame, texture pool ~66 MB of 256 MB.
- Not AGC: a 4K60 VP9 Profile 2 (10-bit HDR) video froze because software VP9
  ran out of the app's 256 MB heap (`send_packet failed: Cannot allocate
  memory`); the renderer kept presenting at 60 fps.
- With AGC as the default: H.264 1080p and VP9 4K on the hardware decoder at
  their full 24 fps (staging copy 0.3 ms and 1.1 ms a picture), Music and
  Library with data, 60 fps throughout.
- Rollback: with `gl_ui` the run logged `renderer: opengl`, EGL opened the
  display once, and the app ran normally.
- AV1 1080p (dav1d, software) on the Dune trailers: fine. A 608x1080 AV1 Short
  showed its first picture in the Shorts frame, then stopped: its download
  never reported progress after opening (no `net ... Mbit/s` line, audio
  starved too) while the renderer kept presenting at 60 fps. That is the
  stream/player side, not AGC; the previous Short (VP9 hardware) played.

Two bugs found on hardware: EVO's video pipelines take a quad as four corners
indexed `{0, 1, 2, 2, 1, 3}` (identity indices drew wedges), and the kit's
`DrawList` breaks runs on texture changes alone, so shapes and text after the
picture join the video's run: only its image instances are the picture.

**Switching.** `main()` chooses the renderer before anything opens the display
(`ps5::choose_renderer`, `src/platform/ps5/agc/agc_renderer.cpp`) and logs
`[YTV] renderer: ...`:

| Flag file (over FTP in `/data/homebrew/PPSA99350/`, or `/download0/hui/dev/`) | Renderer |
|---|---|
| none | AGC (the default since 2026-11-29, `kAgcByDefault = true`) |
| `agc_ui` | AGC (kept for a build that flips the default back) |
| `gl_ui` | ps5-opengl, whatever else is there (the rollback) |

An empty file is enough (`curl -T empty ftp://<console>:2121/data/homebrew/PPSA99350/gl_ui`);
delete it to return to AGC. The host preview (`tools/host-snapshots.sh`) always
uses OpenGL. `agc_proof` still runs the phase-1 screen and is checked first.
Exactly one of EGL and the AGC runtime opens `sceVideoOut` in a run.

**Structure.** `gfx::RenderBackend` / `gfx::TextureHost`
(`src/gfx/render_backend.hpp`) is everything the app uses of a renderer: font
and RGBA textures (`ThumbCache` frees through `release_texture`), the video
picture (`set_video` returns the handle `DrawList::image` draws it with), and
the layers (`backdrop` -> `draw(scene)` -> `draw(overlay)`). `gfx::Renderer` is
the OpenGL one (host preview, rollback) and now owns the NV12 upload that used
to sit in the player screen. `ps5::AgcRenderer` is the AGC one:

- **UI.** `ui_batch.cpp`, EVO's `hui_agc_batch` copied into `src/` and extended:
  a run drawn with the video handle goes to a `VideoDrawer` instead of the SDF
  shader, so the picture sits in its place in the list (under the controls,
  inside the Shorts frame). Fonts and thumbnails use its textures (256-byte
  aligned, freed four frames after release). EVO's GPU texture pool is opened
  at 256 MB (its 64 MB default does not hold 72 thumbnails plus four atlases;
  it steps down if refused; the `agc health` line shows `direct_mem=`).
- **Frame.** `frame_begin`, an opaque black full-screen quad, the layers,
  `present` (vsync paced). The runtime is put in player mode once at start:
  that skips its CPU clear of the back buffer (a 33 MB streamed fill a frame at
  4K) because the quad covers every pixel and `note_ui_drawn` is never called.
- **Backdrops / glass.** The theme uses `BackdropMode::none` and never sets
  `frame.glass`. On AGC another backdrop mode paints its first colour flat, and
  `glass()` logs once and draws nothing. Phase 3 is therefore closed without
  `amdllpc`: no kit feature needs a shader `ui_sdf` lacks.
- **Video.** Not `evo_agc_blit_yuv`: that always fills the whole screen
  (`agc_video_scale`), and Shorts draw into a 9:16 frame. `AgcRenderer` copies
  each new NV12 picture with non-temporal stores into one of four GPU-visible
  staging buffers of its own (`evo_direct_mem_map_gpu`; a buffer is rewritten
  only when no frame in flight can read it, else it waits), then draws it with
  EVO's `video_yuv_nv12_709` (or `video_yuv_nv12` for BT.601) pipeline, the
  viewport set to the picture's rectangle and scale/crop 1. A paused picture is
  drawn from the same buffer every frame, so the two-scanout-buffer problem
  `video_slot_stale` handles does not arise (every frame is fully redrawn).
  Full-range pictures are drawn as limited (logged once). RGBA pictures go
  through four rotating textures. The video pipelines need
  `-DEVO_AGC_HAVE_VIDEO_PIPES=1` on the runtime (now in `build/app.ninja`).
- **Tour pictures.** `evo_agc_runtime_read_scanout` after a GPU idle wait, box
  filtered to 960x540, then the same BMP writer as the GL path.
- **Resolution.** The runtime renders at the panel's own mode (3840x2160 on a
  4K output); `Settings::resolution` does not apply on AGC. (It has no row in
  the restyled Settings, and the GL build of ps5-opengl opens 1080p anyway.)

**Health.** Every 600 frames: EVO's `agc health ... dcb_full= ring_fail=
tex_fail= direct_mem=` and the app's `[YTV] agc ui: ring peak N KB of M KB a
frame, draws peak D, video pictures P` (the ring slot is 128 MB / 3).

Imports are unchanged by all of this (370 symbols, the same set as the
previous deployed build): diff `llvm-readelf-18 --dyn-syms` undefined symbols
of the new `build/eboot.elf` against the last working one
(`ps5-native-tool self --extract` turns a signed `eboot.bin` back into an ELF).

## Next phases

1. ~~Proof: AGC display + one DrawList through `ui_sdf`.~~ Done.
2. ~~The whole UI on AGC.~~ Built and mostly verified (above).
3. ~~Render-to-texture.~~ Not needed by this app's theme (above).
4. Video zero-copy: draw the Videodec2 output slot in place (`is_direct`),
   removing the staging copy.
5. HDR10 output (app flag `0x20000000`, PQ scanout, the `_pq_out` pipelines).
