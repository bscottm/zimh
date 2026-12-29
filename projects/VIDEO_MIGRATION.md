# Video Migration from open-simh `scp-video-improvements`

Port the SDL video re-engineering from open-simh commit 1bd72e77
(branch `scp-video-improvements`) into ZIMH, fixing its defects along
the way, then replace the display phosphor-decay engine with a
tile-based renderer.

This is a staged port, not a cherry-pick. The ZIMH tree has diverged
(the `src/` layout, unit tests, `DIS_LINC`, the P19 phosphor), and
1bd72e77 contains thread races that must not be imported.

## Goals

- SDL owns the process main thread on every host platform; the
  simulator runs in its own thread with an 8 MB stack. SDL requires
  this on macOS and recommends it everywhere, so use one code path.
- Windows larger than the usable screen area are scaled down,
  preserving aspect ratio, with filtered scaling. (Motivating case:
  the IMLAC display on a laptop screen.)
- The GPU renderer is the default.
- Persistent per-window pixel buffer with dirty tracking replaces
  malloc+memcpy per `EVENT_DRAW`.
- Asynchronous beep that does not stall the simulator.
- Display decay work moves off the simulator thread (stage 7).

## Out of Scope

These later commits on the open-simh branch are experimental and are
not ported:

- `display/quadtree.[ch]` and the quadtree display (e9d9b370 and
  following). Stage 7 replaces it.
- Frame-timing experiments: EWMA, render-time feedback, the
  Kalman-filter `FrameRateController` (04929d3a .. ab6c6a97).
- The branch tip, which does not compile as a whole.

Also skipped from 1bd72e77: the scp.c warning cleanups (ZIMH's scp.c
has diverged), the empty `HLP_VIDEOPARAMS` help stub, and the
`sim_defs.h` Windows version changes (ZIMH already covers them in
`cmake/os-features.cmake` and `src/include/sim_platform.h`).

## Target Layout: `src/simvideo/`

The 1bd72e77 `sim_video.c` is over 4000 lines. Split it while
porting so each piece can be tested on its own:

| File               | Contents                                       |
|--------------------|------------------------------------------------|
| `sim_video.c`      | public `vid_*` API called by simulator threads |
| `video_main.c`     | `main()`, event loop, simulator thread, startup |
| `video_events.c`   | user-event registration, dispatch table,       |
|                    | handlers                                       |
| `video_window.c`   | window open/close handshake, rescale,          |
|                    | fullscreen, cursor                             |
| `video_geometry.c` | pure fit, letterbox, mouse mapping (no SDL)    |
| `video_beep.c`     | pure beep state machine + thin audio adapter   |
| `video_sdl.c`      | SDL seam, grown from `sim_video_sdl_hooks`     |
| `video_internal.h` | internal declarations for these files + tests  |

The public header `sim_video.h` keeps its name and include path so
simulator sources do not change. `src/runtime/sim_video.c` is deleted
when `src/simvideo/` replaces it.

### One `simvideo` Library

`src/simvideo/` should build as a single library linked into every
video simulator, instead of being compiled into each
`simhcore`/`simhi64`/`simhz64` `_video` variant. That cuts the number
of core library variants. It requires the video code to be
independent of `USE_INT64`/`USE_ADDR64`:

- Treat `DEVICE *` as an opaque handle. Today `sim_video.c` reads
  device fields (for example the name in `vid_dname()`), and the
  `DEVICE` layout varies with `t_addr`/`t_value` width.
- Route debug output and messages (`sim_debug`, `sim_printf`,
  `sim_messagef`) through a small interface installed by the caller,
  which is also the unit-test seam.
- The `scp_main` call in the main loop becomes a function pointer
  passed to `vid_main()`.
- `display.c` stays in the core libraries for now; it uses the
  display device and SCP time.

### Process Entry Point

`SDL_MAIN_HANDLED` is defined for every video build, so `SDL_main.h`
never renames `main()`. `src/core/main.c` is the only entry point and
calls `vid_main()` when `SIM_VIDEO_MAIN_LOOP` is defined. SDL2's
`SDL_main`/`SDL2main` mechanism is not used: it only wraps platform
startup (it does not run an event loop or create the simulator
thread), it applies only on some platforms, and it silently renames
`main()` in any file that includes `SDL.h` -- which is how
`unit-sim-video-sdl` passed without running a test.

Future option: SDL3's `SDL_MAIN_USE_CALLBACKS` does let SDL own
`main()` and the loop (`SDL_AppInit`, `SDL_AppEvent`,
`SDL_AppIterate`, `SDL_AppQuit`). The registered-event dispatch table
maps onto `SDL_AppEvent` and the frame/tile work onto
`SDL_AppIterate`. Revisit if ZIMH moves to SDL3.

## Defects in 1bd72e77 to Fix While Porting

Line numbers refer to the 1bd72e77 version of each file.

### sim_video.c

- [x] (not ported) Lines 924/929: `!retval == SDL_FALSE` precedence error. The
      `sdl_initialized_cond` condvar and mutex are never created, so
      `do_deferred_initialization` spins on `SDL_CondWait(NULL)`.
- [x] (stage 2) Condvar waits have no predicate loop; spurious wakeups are not
      handled.
- [x] (stage 3) `pixelplane` is written by the simulator thread and memcpy'd by
      the SDL thread with no lock; `draw_mutex` is never taken there
      despite the header comment.
- [x] (stage 3) Texture upload memcpy ignores the locked texture pitch
      (`blit_pitch`).
- [x] (stage 3) Entire frame copied every vsync even when nothing changed.
- [x] (stage 3) Frame loop busy-spins when less than 1 ms remains.
- [x] (stage 3) `vid_draw_window` rejects partially off-screen rectangles
      instead of clipping (breaks `kx10_dpy.c:588`, which draws at
      `x-3, 511-y-3`).
- [x] (stage 3) `simh_close_event` frees `pixelplane` while `vid_draw*` may
      still be writing to it.
- [x] (stage 4) Audio-device failure is fatal (`--retval` leads to `exit(1)`);
      `actualSpec` is uninitialized on the old-SDL path.
- [x] (stage 4) Audio callback `BEEP_IDLE` case loops forever with
      `filled == 0`; `sim_debug(... vid_first() ...)` in the callback
      trips `ASSURE` with no open display.
- [x] (stage 4) `vid_set_beep_duration` frees `beep_data` while the audio
      callback may be using it.
- [x] (stage 4) Deferred init calls `vid_beep_setup(BEEP_LONG)`, overriding a
      device's earlier `vid_set_beep_duration` (the PDP-11 VT's
      `BEEP_SHORT` in `vt_reset` is lost). Make duration per device.
- [x] (stage 2) Error paths call `SDL_Quit()` from the simulator thread (1909,
      1918, 2774).
- [x] (stage 2) `vid_create_window` failure closes `vid_first` instead of the
      window being opened.
- [x] (stage 2) Screenshot condvar/mutex are leaked.
- [x] (stage 1) `preserve_aspect()` passes `(h, aspect_w)` to
      `SDL_SetWindowSize(window, w, h)`: arguments swapped. It also
      compares renderer output size (pixels) with window size (points),
      which differ on HiDPI displays.
- [x] (stage 1) `rescale_window()` ignores `usable.x`/`usable.y` (taskbar or
      menu bar at top/left, secondary monitors), subtracts only the
      left border from the width, and never checks the right/bottom
      edges after moving the window. Message says "2.0.22" but the
      check is for 2.0.12.
- [x] (stage 2) `SDL_QUIT` handler reads `event.user.windowID`; quit events have
      no window ID (reads another union member).
- [x] (stage 3) Event loop drains events only when a frame is due, adding up to
      a frame of input latency.
- [x] (stage 3) After a stall (window drag, debugger), `next_frame_time` is only
      advanced by one increment per frame, so the loop renders a burst
      of catch-up frames. Resynchronize to "now" instead.
- [x] (kept ZIMH's) Startup opens every game controller/joystick and discards the
      handles. ZIMH's callback-managed, unit-tested gamepad code is
      ahead of the branch here; keep ZIMH's.
- [ ] `display.c` `poll_for_events()` handles one mouse event and one
      key event per call, so bursts lag; it sleeps with
      `sim_os_ms_sleep` instead of the `sim_time.h` wrappers.

### Code Quality Notes for the Port (1bd72e77)

- Dispatch and state tables are parallel arrays indexed by enums with
  no size checks. Use designated initializers
  (`[SIMH_EVENT_CLOSE] = {...}`) and `_Static_assert` on the counts.
- Many declarations use empty parameter lists (`static void f();`),
  which in C17 are unprototyped: no argument checking. Use `(void)`.
- File-scope tables (`simh_event_dispatch`, `deferred_startup`) are
  not `static`.
- Error handling by arithmetic (`retval = -1 * (a == NULL || ...)`,
  `--retval`) and an `SDL_bool retval` that means "failed" (the source
  of the `!retval == SDL_FALSE` bug). Use a single `bool ok` or early
  returns with one cleanup path.
- Library code calls `exit(1)` and `abort()`; report and fail the
  operation instead, or use `xrealloc` where fatal is intended.
- Mixed reporting: `fprintf(stderr)`, `fprintf(sim_deb)`,
  `sim_debug`, `sim_printf`, and an unconditional "Display refresh
  rate" message on every startup.
- Mixed naming: `initWindowEventNames`/`getEventName` (camelCase),
  `SimScreenShot_t`, `SIMHEvents`, snake_case elsewhere.
- Compatibility branches for SDL < 2.0.6/2.0.9/2.0.12; ZIMH targets a
  recent SDL2, so drop them.
- Legacy types (`int32`, `uint8`) instead of `<stdint.h>` names.
- `main()` and `sim_video_system_init()` are long functions mixing
  unrelated setup (SDL, display mode, audio, controllers), which makes
  them untestable. The `src/simvideo/` split addresses this.
- The color palette double indirection (`beam_colors` index ->
  `disp_colors[].pixel_color`) dates from 8-bit palettes. With 32-bit
  pixels, store the pixel value in the table directly and drop the
  linear-search dedup.

### display.c

- [ ] `vid_open` failure is ignored; the following `vid_map_rgb` trips
      the `vid_first` `ASSURE`.
- [ ] `disp_colors` and `points` are not freed on close or failure.
- [ ] `beam_colors[..][..][0]` relies on zero-init meaning black.
- [ ] `refresh_elapsed` counts calls, not `DELAY_UNIT`s (inherited
      from the original code).

### display.c in ZIMH Today (found by stage 0 characterization)

Pinned down by `tests/unit/src/components/display/test_display.c`:

- [x] `display_close()` leaves the static `queue_interval` stale when
      points are still lit. After re-init, every point decays early
      (by the stale amount, on every step) until the screen goes dark.
      Fixed in stage 0: `display_init()` resets it.
- [x] (stage 7) Off-by-one between plotting and aging: `intensify()` and
      `display_repaint()` draw `colors[..][ttl - 1]`, `display_age()`
      draws `colors[..][--ttl]`. The first aging step redraws the plot
      color, and a repaint shows points one step dimmer than their last
      aging draw. Stage 7 first made age a `colors[..][NTTL - 1 - a]`,
      then restored the newest color for two steps on purpose (see the
      stage 7 flicker fixes): it is what kept once-per-step refreshes
      solid. Repaints and aging now agree (`AGE_SHADE()`).
- [ ] A failed `display_init()` (unknown type or `ws_init` failure)
      disables the display for the life of the process (`init_failed`
      is never cleared).
- [x] (stage 7) The "brighten if recently drawn" experiment makes
      repeated plots of one point at a fixed level alternate between
      that level and the next one up. Now a brightened point stays
      brightened.
- [ ] `display_point()` does not range-check `level`; an out-of-range
      level indexes past the color table.
- [x] (stage 7) `refresh_elapsed` counts `display_age()` calls, not
      `DELAY_UNIT`s, so the sync rate depends on how often a simulator
      calls `display_age()`. The step clock now counts microseconds.

### scp.c (SHOW VERSION)

- [x] (stage 6) pthread stack-size report reads a fresh default attribute
      object, not the running thread. Use `pthread_getattr_np` (Linux)
      or `pthread_get_stacksize_np` (macOS).
- [x] (stage 6) Windows stack-size report prints `ULONG_PTR` with `%lu`.

## Stages

Each stage is one or more commits. Per `projects/TESTING.md`, each
stage starts with tests: characterization tests for code being
changed, test-first for new code. Pure logic is separated from SDL so
it is testable without a window or audio device.

### Stage 0: Safety Net

- [x] Re-enable `unit-sim-video-sdl`. It had silently run SCP instead
      of its tests (SDL renamed its `main()`); fixed by defining
      `SDL_MAIN_HANDLED` and making `src/core/main.c` call
      `vid_main()`. Two screenshot tests that open a real window are
      skipped until stage 2. `add_unit_test` fails a `FEATURE_VIDEO`
      test whose output shows the SCP banner.
- [x] Characterization tests for `display.c`
      (`tests/unit/src/components/display/test_display.c`) using a
      fake `ws_*` backend that records every call. These are the
      oracle for stages 3, 5 and 7.

### Stage 1: Rescaling

- [x] `src/simvideo/video_geometry.c` (the first `simvideo` library
      source, no SDL): `vid_fit_window()` (native size + decorations +
      usable display bounds -> client rect), `vid_letterbox()` (now
      behind `vid_stretch()`), and `vid_window_to_native()` /
      `vid_native_to_window()` for mouse positions and warps (HiDPI,
      letterbox bars, stretch). Tests in
      `tests/unit/src/simvideo/test_video_geometry.c`, including the
      IMLAC-on-a-laptop case, VR48, multiple displays and a round-trip
      property.
- [x] Window creation and `vid_set_window_size()` (both the
      `EVENT_SIZE` and direct paths) fit the window to its display and
      report the scale when shrunk. User resizes need no snapping:
      `vid_stretch()` letterboxes every frame.
- [x] Filtering: linear when the frame is drawn below native size,
      nearest otherwise (SDL >= 2.0.12).
- [x] GPU renderer default (the `"software"` render-driver hint is
      gone). That needed two fixes for state the software renderer
      happened to preserve:
      - Blending windows (`vid_set_alpha_mode()`, the PDP-10 color
        scope) accumulated on the backbuffer, which GPU renderers
        discard on present. They now blend into a frame-sized render
        target (`vid_canvas`), which also lets them scale.
      - Screenshots read the backbuffer after present, and read the
        wrong region whenever the window was scaled. `vid_read_frame()`
        reads the native frame through a render target.
- [x] Mouse mapping: positions (and uncaptured motion) are in frame
      pixels at any scale; captured relative motion stays raw. Skipped
      when a logical size is set (Dazzler), where SDL maps itself.
- [x] Integration tests (`unit-sim-video-sdl`, dummy driver, 1024x768
      display) through `sim_video_test_probe_window()`: fit, mapping at
      the window center, blended drawing and native readback. A
      mutation back to backbuffer readback fails three of them.
- [x] `#ifdef SDL_WINDOW_RESIZABLE` tested an enum constant, so it was
      always false: `SIM_VID_RESIZABLE` (Dazzler, VDM-1) never made a
      window resizable. The guard is gone; integer scaling is skipped
      when the window had to shrink (it cannot go below 1:1).

Known limits, for later stages:

- Decoration sizes come from `SDL_GetWindowBordersSize()`. X11 window
  managers may report them only after the window is mapped; until
  then they count as 0 and the title bar can still land off-screen.
  Stage 2's window code can refit on the first `SDL_WINDOWEVENT_SHOWN`.
- Warps go to the window with mouse focus (`SDL_WarpMouseInWindow(NULL,
  ...)`) but map through the calling window's geometry; correct for one
  window, as before.
- ~~Render targets are lost on a Direct3D device reset~~ (stage 3:
  blending moved to the frame buffer; no render target remains).
- ~~`vid_format` is never freed~~ (stage 3: `vid_format` is gone).

### Stage 2: SDL Event Loop on the Main Thread

The code stays in `src/runtime/sim_video.c` for now. It still uses
`DEVICE`, `sim_debug` and SCP status codes, so moving it into the
`simvideo` library would make that library depend on the simulator
core (a link cycle). The split into `video_main.c` / `video_events.c`
/ `video_window.c` waits until the device interface is opaque.

- [x] `vid_main(argc, argv, sim_main)`: the SDL event loop owns the
      main thread on every platform (`SIM_VIDEO_MAIN_LOOP` everywhere
      except the BESM6 SDL hack outside Windows); the simulator runs
      on an 8 MB thread, falling back to the default stack. If SDL or
      the thread cannot start, `sim_main` runs directly. Video
      subsystem startup is deferred to the first window or SHOW VIDEO.
- [x] One registered user-event type (`SDL_RegisterEvents`) with an
      event-code enum and a dispatch table (`vid_event_table`, size
      checked by `_Static_assert`); one handler per event.
- [x] Requests (open, close, show, screenshot, call) wait on a condvar
      with a predicate loop, replacing the 20 x 100 ms sleep loop and
      the `_show_*` / `_screenshot_*` globals. A request made on the
      loop thread runs directly. Redraws coalesce per window.
- [x] `vid_is_active()` replaces the `vid_active` global (VAX
      `vax_va.c`, `vax_vc.c`, `vax4xx_va.c`, `vax4xx_vc.c`,
      `vax4xx_ve.c`, and tests).
- [x] `vid_thread`, the old `vid_main` and the `#if
      SIM_VIDEO_MAIN_LOOP` branches are gone.
- [x] Tests (`unit-sim-video-sdl` now runs under `vid_main`, dummy
      driver): tests run beside the loop, the 8 MB stack and its
      fallback, thread start failure, every event code has a handler,
      open/close of two windows through the loop, a draw after close is
      discarded, SHOW VIDEO through the loop, and a screenshot of a
      drawn pattern read back from the BMP. A fake SDL for the loop
      itself was not needed: the dummy driver runs the real loop.

Bugs found and fixed on the way:

- `_vid_screenshot` used overlapping channel masks when `sim_end` was
  0, so screenshots failed on big-endian hosts (and in unit tests).
- `vid_draw_window` left `vid_dst_last` pointing at a freed buffer
  when the event push failed.
- `vid_new_window` error paths called `SDL_Quit()` under other open
  windows.
- The event-window cache could return a closed window; lookups now
  require `vid_ready`.
- An obsolete "SDL2 2.0.14 bug" dump printed for every trailing event
  of a closed window; it is now a debug message.

Known limits, for later stages:

- ~~`vid_open_window` links the window list on the simulator thread~~
  (stage 3: list updates happen on the loop thread).
- ~~`SDL_CreateCursor` still runs on the simulator thread~~ (stage 3).
- Only Windows was tested here; the main loop on Linux and macOS needs
  a run on those hosts.
- The X11 refit on `SDL_WINDOWEVENT_SHOWN` (stage 1) is not done yet.

### Stage 3: Pixel Buffer and Frame Loop

- [x] Each window has a persistent ARGB8888 frame buffer
      (`vid_pixels`) guarded by `vid_draw_mutex`. `vid_draw_window()`
      writes straight into it: clipped to the frame
      (`vid_clip_draw()`), blended in software for alpha modes
      (`vid_blend_pixel()`, SDL's formulas, rounding down so repeated
      fades reach black), and added to one dirty rectangle. No per-draw
      allocation or event remains, and the old "merge into the
      unprocessed draw" hack is gone. Pure code and tests in
      `src/simvideo/video_pixels.c`.
- [x] Because blending happens in the frame buffer, the stage 1 render
      target canvas is gone, and screenshots copy the frame buffer
      instead of reading the GPU back. The texture is uploaded with the
      frame's own pitch, dirty rectangle only, at present time.
- [x] The loop sleeps (`SDL_WaitEventTimeout`) until the earliest
      deadline and presents a refreshed window at once, or at most once
      per 16 ms frame however often it is refreshed. A draw without a
      refresh is not presented (as before). Pure pacing and clock code
      and tests in `src/simvideo/video_frame.c`; a stalled clock
      resynchronizes instead of bursting.
- [x] `vid_set_frame_callback(vptr, period_ms, fn, arg)`: a per-window
      callback on the SDL thread, run on its own step clock; what it
      draws is presented without a refresh. It may close its window.
- [x] Safe teardown: the frame buffer is freed under the draw mutex,
      so a late draw finds it gone and is ignored.
- [x] Also moved onto the SDL thread: window list updates (linking on
      open, `vid_close_all()` walks the list there) and
      `SDL_CreateCursor()` (simulator threads post a copy of the cursor
      bits). Colors map arithmetically (frames are always ARGB8888), so
      `vid_map_rgb()` works with no window open and `vid_format` (and
      its leak) is gone.
- [x] (stage 7 did it) Deviation: `display.c` does **not** run its
      aging pass through the frame callback yet. Its delta queue is touched by the
      simulator thread on every `display_point()`, so running
      `display_age()` on the SDL thread would need a lock around a data
      structure that stage 7 deletes. Stage 7 builds the tile design on
      the callback instead (the simulator thread only stamps pixels and
      sets dirty bits; the step clock ages tiles on the SDL thread).

Tests: `unit-video-pixels` (19), `unit-video-frame` (7), and in
`unit-sim-video-sdl`: refresh-only presents, refresh-storm pacing,
clipping, blending, colors without a window, the frame callback (clock,
thread, unasked present, removal, closing its own window), close-all,
cursor copying, and the probe now presents between two half-frame draws
and reads the texture back from the GPU to prove partial uploads land
at the right place. Mutation checks (upload without the dirty offset,
no pacing, no clip offset, no blending, no present after a callback)
each fail at least one test.

### Stage 4: Asynchronous Beep

- [x] `src/simvideo/video_beep.c`: state machine (idle, start, tone,
      gap, done) as pure logic, tested sample by sample
      (`unit-video-beep`, 11 tests): buffer boundaries, beeps queued
      during a tone or gap play after a 75 ms gap, a cap of 8 queued
      beeps, a beep in DONE restarts at once.
- [x] SDL adapter: the audio device opens on the first beep (not at
      startup, as before), with `SDL_OpenAudioDevice`; failure only
      disables the beep. The SDL thread requests beeps under the device
      lock and pauses the device once the machine is idle. `vid_beep()`
      returns at once; it used to block the simulator for the beep's
      duration plus 100 ms.
- [x] `vid_set_beep_duration()` (`BEEP_SHORT`/`MEDIUM`/`LONG`, 90/195/400
      ms) takes effect on the next beep that starts from silence; the
      tone is never freed while playing. One duration per process (a
      simulator has one bell), not per device.
- [x] `vid_set_beep_duration(BEEP_SHORT)` in
      `simulators/PDP11/pdp11_vt.c` `vt_reset`.
- [x] The tone is a true 330 Hz sine. The old code computed
      `sin(i * pi * 660 / rate)`, which is also 330 Hz but only by a
      factor-of-two slip in the formula.

Tests in `unit-sim-video-sdl` (the dummy audio driver consumes samples):
two beeps return in under 200 ms and play out, and a new duration
changes the tone's length.

Known limits, for later stages:

- One bounding dirty rectangle per window: two small draws in opposite
  corners upload the whole frame between them. Stage 7's tiles replace
  it.
- A thread drawing into a window while another thread closes it can
  still race on the draw mutex itself. All simulators draw and close
  from the simulator thread.
- `vid_beep()` with no event loop (the BESM6 hack outside Windows)
  plays, but nothing pauses the audio device afterwards.

### Stage 5: Display Library Cleanup

- [x] Delete `x11.c`, `win32.c`, `carbon.c` (completes, and removes,
      `projects/DISPLAY_BACKENDS.md`). The README and the `tst340.c`
      build note no longer mention them. `test.c`, `tst340.c` and
      `vttest.c` stay as examples but are not built: they would need
      sim_video, and through it SCP.
- [x] Keep a small backend interface (`ws.h`) as `display.c`'s test seam.
      Deviation: the `ws_` names and the header name are kept, since
      they are accurate and have two users (`sim_ws.c` and the fake in
      `test_display.c`); the types change instead:
  - colors are `uint32_t` pixels rather than `void *` handles, so
    `ws_color_black()`/`ws_color_white()` and the allocation-failure
    fallback in `phosphor_init()` are gone;
  - `ws_init()` returns `bool` and loses its unused `ncolors`;
    `ws_poll()` loses its unused value pointer and result;
  - device pointers are `struct DEVICE *` throughout the display
    library (`display.h`, `vt11.h`, `ng.h`, `type340.h`, `iii.h`),
    declared incomplete so the headers do not need `sim_defs.h`.
- [x] Palette. Deviation: 1bd72e77's deduplicating palette
      (`beam_colors` indices into `disp_colors`) is the same linear
      dedup `sim_ws.c` already had, behind a second indirection. Both
      are dropped: `display.c` stores pixels directly in
      `colors[2][NLEVELS][NTTL]`, with age 0 explicitly black.
- [x] `sim_ws.c` fixes:
  - `ws_color_rgb()` returned pointers into an array it later
    `realloc()`ed, so stored colors could dangle;
  - `ws_display_point()` accepted `x == xpixels` and `y == ypixels`
    (the latter wrote before the frame) and negative coordinates;
  - dead `PIX_SIZE` scaling (always 1, and wrong if larger) removed;
  - SDL's `Uint8` replaced with `uint8_t`, so the backend needs no SDL
    headers;
  - `SIM_KEY_BACKSLASH` did not set `display_last_char` (only
    `SIM_KEY_LEFT_BACKSLASH` did);
  - a failed open leaves no frame behind, `ws_sync()` before an open
    is a no-op, and `ws_shutdown()` frees the frame;
  - a cursor that cannot be made is skipped rather than dereferenced.
- [x] `sim_ws.c` unit tests (`unit-sim-ws`): window open and failure,
      frame clearing, y inversion and clipping, light pen and cursor
      switching, tablet mode, key mapping, `display_last_char`, the
      keyboard hook, cursor image decoding, `os_elapsed()`, and the
      poll sleep. The real sim_video is linked too, so the test renames
      the `vid_*` calls `sim_ws.c` makes to fakes with macros.
- [x] vt11/ng: the `#define DEVICE void` hack and its `printf`
      fallback are gone; both include `sim_defs.h`/`scp.h` and their
      `DEBUGF` is a one-line wrapper over `sim_debug()`, which also
      skips the call entirely when debugging is off (it used to call
      `_sim_debug_device()` for every traced instruction). Deviation:
      `DEBUGF` stays as that wrapper rather than spelling out
      `sim_debug (vt11_dbit, vt11_dptr, ...)` at 120 call sites.
      Enum renames `CHAR` -> `VT11CHAR`, `POINT` -> `ABSPOINT`.
- [x] Keep ZIMH-only `DIS_LINC` and `color_p19` (untouched).

Not done here: `type340.c` keeps its compile-time `printf` `DEBUGF`;
the shift state in `key_to_ascii()` does not apply to digits
(`!` cannot be typed); `ws_sync()` still draws the whole frame on
every sync (stage 7's tiles replace it).

### Stage 6: Leftovers

- [x] SHOW VERSION reports the running thread's stack, through
      `sim_os_thread_stack_size()` in `src/lib/sim_threads.c`:
      `GetCurrentThreadStackLimits` (Windows), `pthread_getattr_np`
      (Linux), `pthread_attr_get_np` (FreeBSD),
      `pthread_get_stacksize_np` (macOS); elsewhere it says "unknown".
      It prints "Simulator executing in its own thread" when
      `vid_sim_has_own_thread()` (the caller runs beside `vid_main()`'s
      event loop). Unlike 1bd72e77 the stack line is printed for every
      threaded (`SIM_ASYNCH_IO`) build, not only video ones.
- [x] `tt2500_tv.c` "VVID" debug flag.

Tests: `unit-thread-ops` (this thread; a new thread made with a 3 MB
stack reports 3 MB, not the default; the SHOW VERSION line) and
`unit-sim-video-sdl` (the tests, on `vid_main()`'s simulator thread,
see their own thread and an 8 MB stack; the loop thread does not).

### Stage 7: Tile-Based Phosphor Decay

- [x] Per pixel, one packed `uint32_t` stamp (`_Atomic`): 24-bit step
      lit on, a lit bit, 6-bit level, 1-bit color; 0 is dark. Stamps
      are rounded to the step clock, so all pixels change decay step
      together (a point plotted late in a step dims as early as one
      plotted at its start, at most one step sooner than before).
- [x] The step clock (`now_step`) is advanced by `display_age()` every
      `refresh_interval` `DELAY_UNIT`s of simulated time, counted in
      microseconds. A stopped simulator freezes the display. Each call
      that completes a step polls for input once (it used to poll and
      upload the whole frame).
- [x] The simulator thread only stores the stamp (relaxed) and sets
      the 32x32 tile's dirty flag (release). Plotting costs a load and
      two stores; aging costs nothing on the simulator thread.
- [x] `display_frame()`, the `vid_set_frame_callback()` callback (10 ms,
      SDL thread), takes the dirty flags (acquire), and redraws dirty
      tiles, plus every active tile when the clock has moved, from the
      precomputed color table, with one `ws_draw()` per tile. Tiles
      with nothing lit leave the active list (dense array, swap-remove;
      no heap, since every tile ages on the shared clock). Dark pixels'
      stamps are cleared with a compare-and-swap that loses to a new
      plot, so idle stamps cannot alias when the clock wraps.
- [x] A stamp made after the frame read the clock counts as new rather
      than 16 million steps old.
- [x] `ws.h`: `ws_display_point()`/`ws_sync()` are replaced by
      `ws_set_frame_callback()` and `ws_draw()` (window coordinates,
      top-left origin: stamps are stored in screen order). `sim_ws.c`
      uses the per-window API (`vid_open_window()` and friends) to have
      a window for the callback, no longer keeps its own frame copy,
      and clears the window at open.
- [x] `display_close()` removes the callback (synchronous, so the frame
      function has stopped) before closing the window and freeing the
      stamps. A failure to install it fails `display_init()`.
- [x] `display_repaint()` marks every tile dirty. `display_sync()` only
      polls. `display_is_blank()` compares the clock with the latest
      plot's step.

Kept on purpose: the "brighten if recently drawn" experiment (made
stable, below) and the global `init_failed`.

Flicker fixes, found by running the VT11 Lunar Lander and Imlac SSV
against ITS with temporary frame statistics and screen captures:

- [x] The brighten experiment alternated a refreshed point between
      level L and L+1. The old code synced the window to the simulator
      thread, which always sampled the same phase; `display_frame()`
      samples at arbitrary moments and showed a random mix (VT11
      flicker), and every plot changed its stamp (38M stamp writes a
      second on Lunar Lander). A point brightened from L now stays at
      L+1: 2.1M writes a second, about one per lit pixel per step.
- [x] With only age 0 at full brightness, a display refreshed once per
      step pulsed as a whole: an Imlac syncs to 40 Hz, the same 25 ms
      as the P31 step, and the two drift, so 4 to 9 frames a second
      showed the whole screen one level (about 84%) dimmer. A new point
      now holds full brightness for ages 0 and 1 (`AGE_SHADE()`), as the
      old delta queue did by accident, and lives `NTTL` steps.

Tests (`unit-display`, rewritten, 54 tests): stamp packing, step age
wraparound and future stamps, the clock in simulated microseconds and
its wrap, the age-to-color mapping for the whole lifetime, a stable
brightened point, lines clipped at every edge and stepped in pixels at
half resolution, tiles drawn only
when changed, swap removal across three tiles going dark in turn, edge
tiles clipped (LINC 512x511), a frozen clock, repaint, stamp clearing,
close ordering, and a two-thread stress test (plotting races at least
50 frames; afterwards the frame must match the stamps exactly).
Mutations (no swap fix-up, no stamp clearing, no future-stamp rule, no
dirty mark, forward iteration while removing, no y flip) each fail 2 to
50 tests. `unit-sim-ws` covers the window API, `ws_draw()` and the
callback adapter. A PDP-1 run (dummy SDL driver, `dpy` at the origin in
a loop) screenshots one lit pixel at the window center.

Not done here: `test.c` (not built) still calls `ws_display_point()`.

## Related Issues Found

- [ ] Nothing frees the `VID_DISPLAY` that `vid_open_window()`
      allocates: `vid_close_window()` does not, and its callers
      (`s100_dazzler.c`, `ka10_dd.c`, `kx10_dpy.c`, `pdp11_tv.c`,
      `tt2500_tv.c`) just drop the pointer. `sim_ws.c` frees its own.
      Either `vid_close_window()` should take a `VID_DISPLAY **` and
      free, or every caller should.
- [ ] Unverified since stage 2: a display window closed by the user
      (window manager close) may leave `sim_ws.c` and `display.c`
      believing it is open (the old "BUGS" note in `sim_ws.c`). Needs a
      test.
- [ ] Imlac: `crt_reset()` treats the power-up reset (`-P`) like a
      disabled CRT, so it closes the display and cancels the CRT unit.
      After startup, a plain `go` (no `reset` or `run`) never calls
      `display_age()`: the display initializes lazily on the first
      plot, but nothing ever fades.
- [x] Imlac: drawing vectors is slow. A display list that redraws a
      box with diagonals continuously (no sync) runs the simulator at
      about 0.15x real time, at about 35M single-point plots a second.
      `display_line()` plotted every point through `display_point()`.
      Now it scales the ends once, reads the step clock once and stamps
      each pixel directly (`stamp_pixel()`), checking pixels against
      the display only when an end is off it: about 1.4x faster on that
      box. The rest is one store per pixel; `GPU_VECTORS.md` describes
      drawing segments instead.

- [ ] `src/include/sim_platform.h:16` defines `WINDOWS_LEAN_AND_MEAN`;
      Windows expects `WIN32_LEAN_AND_MEAN`, so it has no effect.
      Fixing it may expose code relying on the extra Windows headers,
      so it needs its own build check.
