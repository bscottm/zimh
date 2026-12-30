# GPU Vector Rendering for the XY Displays

Draw the XY displays (`src/components/display/display.c`) as vectors on
the GPU instead of rasterizing every point into a CPU bitmap. This is a
design note for a prototype; nothing here is implemented yet.

## Why

Today the simulator thread turns every point and every line into
pixels: `display_line()` runs Bresenham and stamps each pixel, and the
SDL thread recomputes the decay of every lit pixel and uploads tiles.
That has three costs:

- **Rescaling.** The frame is a fixed bitmap (1024x1024 for the Imlac
  and VR17), and the window scales it. Shrunk to fit a laptop screen
  (the Imlac at 96%), one-pixel vectors are filtered thin and soft;
  enlarged, they are blocky. Vectors drawn at the window's own
  resolution stay sharp at any size, including full screen and HiDPI.
- **Simulator-thread work.** A line costs one store per pixel on the
  simulator thread. An Imlac display list that redraws a box with its
  diagonals costs about 5,000 pixels per refresh where it could cost 6
  segments. (The fast line path in display.c reduces the per-pixel
  cost, but not the count.)
- **Effects.** Beam width, glow and bloom are natural on a GPU and
  expensive per pixel on a CPU.

## Proposed Design

### Simulator side

- `display_point()` and `display_line()` append a segment
  `{x1, y1, x2, y2, level, color, step}` to a single-producer,
  single-consumer ring buffer. A point is a zero-length segment. The
  step is the current value of the step clock, as stamps carry today.
- The light pen stays on the CPU: test the pen's distance from each
  segment as it is appended (today `display_point()` tests per point;
  `display_line()` does not test at all).
- `display_age()` keeps advancing the step clock on simulated time, so a
  stopped simulator still freezes the display.
- Repeated refreshes of the same picture append the same segments again
  and again. The renderer, not the simulator, absorbs that (max blend,
  below).
- If the ring buffer fills, the producer must not block the simulator.
  Options: drop the oldest unrendered segments, or fall back to stamping
  pixels for that burst. Decide in the prototype.

### SDL thread

- Keep a persistence render target per phosphor component, at window
  resolution (`SDL_TEXTUREACCESS_TARGET`).
- Each frame:
  1. Fade each target by the decay for the simulated time since the
     last frame: `0.5 ** (delta_sim / half_life)`, as a full-screen quad
     with a multiply blend.
  2. Draw the new segments as antialiased quads (`SDL_RenderGeometry`,
     SDL 2.0.18+), with a maximum blend (`SDL_ComposeCustomBlendMode`
     with `SDL_BLENDOPERATION_MAXIMUM`), so redrawing a line refreshes
     it without making it brighter.
  3. Composite the targets into the window with the phosphor colors,
     then present.
- Beam width and glow become parameters of the quad shape and the
  composite.

## Problems to Solve

1. **The pulse returns.** Continuous fading brings back the problem
   that `AGE_SHADE()` solved in display.c. A display refreshed once per
   step (an Imlac synced to 40 Hz, against the 25 ms P31 step) fades to
   about 84% between refreshes. Frames sample that at moments that drift
   against the refresh, so the whole screen pulses. Fix with two
   layers: a fresh layer, cleared each step and composited at full
   brightness, and the decaying layer, into which the fresh layer is
   merged when the step ends. That reproduces "full brightness for two
   steps".
2. **Multi-component phosphors.** P7 (blue flash, long yellow
   persistence) has two decay curves. Use one target per component
   (two for P7, one for P31), each faded by its own half-life, mixed in
   the composite. The CPU color tables get this for free today.
3. **Intensity levels and the brighten rule.** Levels map to the
   segment's brightness. The "brighten if recently drawn" rule in
   `intensify()` reads the pixel's previous stamp, which a segment
   renderer does not have. Decide whether to drop it or model it some
   other way, and check old screenshots for the difference.
4. **Testing.** GPU output cannot be unit tested. Keep the segment
   stream, the light pen test, the ring buffer and the decay arithmetic
   as plain functions on the CPU side with full tests; keep the
   renderer thin.
5. **The CPU path stays.** The dummy SDL driver, `screenshot`, the unit
   tests and the software renderer (which has no render targets or max
   blend) all need a CPU rasterizer. So there are two renderers behind
   one interface, chosen when the window opens. The stamp and tile code
   is that CPU renderer.
6. **Renderer support.** The default renderer on Windows is Direct3D 9
   (it reports the target-texture flag), not Direct3D 11. Render
   targets and the maximum blend should work on Direct3D 9 and 11,
   Metal and OpenGL, but the maximum blend on Direct3D 9 is not
   verified. Check each, and fall back to the CPU
   path when `SDL_ComposeCustomBlendMode()` is not supported.
7. **Per simulator.** Point-only displays (PDP-1 Type 30, TX-0) gain
   sharp scaling but no speed. VT11 text is strokes and gains both.
   Check every `display_*` user: the simulators that call
   `display_init()` (`pdp1_dpy.c`, `pdp8_dpy.c`, `tx0_dpy.c`,
   `imlac_crt.c`, `linc_crt.c`, `tt2500_crt.c`, `ka10_iii.c`) and the
   display components (`vt11.c`, `type340.c`, `iii.c`, `ng.c`).

## Intermediate Step: Sparse Lit-Point Lists

A smaller step that can land before the segment ring, and that the ring
design reuses. Today `draw_tile()` scans all 1,024 stamps of every
active 32x32 tile on each step, writes 1,024 colors into the CPU frame
buffer (`vid_draw_window`), and `vid_upload` pushes the dirty rectangle
to the texture. A line crossing a tile lights about 32 of its 1,024
pixels but costs the same as a full tile. Make the cost follow the
lit pixels, and plot them in bulk.

### Design

- The simulator thread is unchanged. It keeps the dense atomic
  `stamps[]`: a store by (x, y) is O(1) and lock-free, and
  `stamp_pixel()` needs the old stamp for the brighten rule and the
  skip-if-unchanged rule. A sparse list written from that thread would
  need a concurrent slot allocator and would collect duplicates on every
  re-plot.
- The display thread owns a per-tile list of lit points, kept as
  parallel arrays: `SDL_Point pt[]` and the stamp for each point, so the
  points can be handed to SDL as one slice. The list is rebuilt from the
  dense stamps (one 1,024-entry scan, as today) only when the tile is
  dirty. On a step tick without new plots, aging walks the list and
  never touches the dark pixels. A point whose age passes `LIFETIME`
  drops out of the list and has its stamp cleared, as `draw_tile()` does
  now.
- Plotting buckets the points by final color (the
  `colors[color][level][shade]` value) with a counting sort. Each
  non-empty bucket costs one `SDL_SetRenderDrawColor` and one
  `SDL_RenderDrawPoints`.
- The same arrays later feed `SDL_RenderGeometry` with a color per
  vertex, which removes the buckets and is the GPU-friendly form.
- Draw into a persistent `SDL_TEXTUREACCESS_TARGET` texture of
  `xpixels` by `ypixels`. For each tile to redraw: set the clip
  rectangle to the tile, fill it black, draw its points. `vid_update`
  then copies the target to the window as it copies the streaming
  texture now, so the scale filter choice is unchanged. The alternative,
  clearing and redrawing every lit point on every present, gives up the
  incremental redraw.

### Screen capture

The backbuffer is undefined after `SDL_RenderPresent`, so a capture
that reads it must run before the present. With a persistent target the
pixels survive presents and `SDL_RenderReadPixels` can read the target
at any point on the SDL thread. The frame callback already runs on the
SDL thread immediately before `vid_present` (`vid_service_windows`).
Two changes follow:

- The renderer is not thread-safe, so a screenshot request must be
  marshaled to the SDL thread, the way `vid_request` already does.
- `_vid_screenshot` copies the CPU frame buffer (`vid_copy_frame`),
  which these windows would stop filling. It needs a capture hook that
  reads the target instead. `vid_read_texture` already reads a texture
  back through a render target, and is the model.

### Measurements (2026-12-30)

Temporary counters in `display_frame()` and `draw_tile()` (not
committed), RelWithDebInfo on Windows, 1024x1024 display, 32x32 tiles.
`display_frame()` runs about 100 times a second.

| | VT11 (Lunar Lander) | Imlac (SSV on ITS) |
|---|---|---|
| Active tiles | about 68 | 27 to 357 (peak 417) |
| Lit pixels per drawn tile | about 78 of 1,024 | 50 to 93 |
| Time per drawn tile | about 2.5 us | 2.4 to 3.6 us |
| Time in `display_frame()` | 175 us per frame | up to 730 us per frame |
| Share of one core (SDL thread) | about 1.8% | up to 7% |

Tiles drawn per second by lit-pixel count, in the busiest steady state
of each run:

| Lit pixels | VT11 | Imlac (357 active tiles) |
|---|---|---|
| 1 to 32 | 2,800 | 3,600 |
| 33 to 128 | 3,000 | 18,300 |
| 129 to 256 | 300 | 1,000 |
| 257 to 512 | 800 | 0 |
| 513 and up | 0 | 0 |

What this says:

- About 93% of the pixels `draw_tile()` scans are dark. A sparse list
  would cut that loop by roughly 14x.
- The CPU saving is small in absolute terms (at most 7% of one core on
  the SDL thread, in the densest Imlac screen seen). The case for the
  change is the GPU path and sharp scaling more than speed.
- No tile was more than half lit on the Imlac, and the VT11's densest
  tiles (about 800 a second, probably text rows) were a quarter to a
  half lit. A dense-path fallback looks unnecessary for these two; it is
  not yet known for the PDP-1 (P7).

### Upload and present measurements (2026-12-30)

Temporary timers in `vid_upload()` and `vid_update()` (not committed;
saved as a patch in `tmp/measurement-timers.patch`), same build. Per
second, the SDL thread, in the steady state of each run. These are the
default renderer, which is Direct3D 9 (`direct3d`), not Direct3D 11.

| | PDP-1 (Spacewar, P7) | Imlac (SSV on ITS) |
|---|---|---|
| Presents per second | about 61 | about 60 |
| Dirty rectangle, share of frame | 70 to 87% (max 100%) | 63 to 66% (max 73%) |
| `SDL_UpdateTexture` | about 100 us | 300 to 340 us |
| `SDL_RenderClear` + `SDL_RenderCopy` | 2.6 us | 2.7 us |
| `SDL_RenderPresent` | 1.16 to 1.24 ms | 1.09 to 1.21 ms |
| `display_frame()` | 80 to 100 us, 100/s | 690 to 830 us, 100/s |

As a share of one core: the present is about 7% on both, the upload
0.6% (PDP-1) to 2% (Imlac), and `display_frame()` 1% (PDP-1) to 7%
(Imlac).

What this says:

- The dirty region is one bounding rectangle (`vid_rect_union`), and it
  does cover most of the frame: scattered tiles upload 63 to 87% of it.
  It is cheap anyway, because a streaming upload of a few MB costs
  100 to 340 us.
- On Direct3D 9 the present costs more than everything else on the SDL
  thread combined, on both simulators, and does not depend on how the
  tiles are produced. Sparse lists and per-tile points cannot reduce
  it. It is not waiting for vsync: the default renderer is not vsynced,
  forcing vsync off changed nothing (886 to 972 us), and forcing it on
  raised the present to 1.1 to 6.2 ms. `SDL_RenderFlush` before the
  present took about 110 us, so nearly all of it is the swap itself.
- Direct3D 11 (`SDL_RENDER_DRIVER=direct3d11`, Imlac, dirty region 19 to
  65%) moves the cost: the present drops to 70 to 120 us, but
  `SDL_UpdateTexture` rises to about 0.5 ms (20% dirty) and 1 ms (65%
  dirty). The total is about 0.3 to 0.4 ms per frame lower, roughly 2%
  of a core. The runs drew different screens, so this is an estimate.
- So a persistent render target saves the upload and the CPU frame
  buffer writes: up to 2% of a core on D3D9, up to about 6% on D3D11.
  It does not change the D3D9 present.
- PDP-1 tiles are mostly sparse (about 2,400 of 2,750 drawn tiles have
  1 to 32 lit pixels), but about 5% have more than 256 and some report
  more than 512. The dense-path fallback question is still open for P7.
- Not measured: the PDP-1 under D3D11, and end-to-end latency (D3D11
  may defer a wait to the next frame that the SDL thread's own timers do
  not show).
- Why the default is D3D9 is not known. Switching the default to D3D11
  affects every simulator with a window; that is a separate question
  and not part of this refactor.

### Risks and open questions

- Dense content (VT11 text, P7 persistence with much of the screen lit)
  may be slower with one point per draw than with the dense blit,
  especially on the software renderer. Measure lit pixels per active
  tile on the Imlac, PDP-1 and VT11 first, and pick a density threshold
  above which a tile keeps the dense path.
- The CPU path stays for the dummy driver and the unit tests. Make the
  point list the one aging code path with two sinks: a CPU rasterizer
  into `tile_pixels`, and the point plotter. Tests then check the
  bucket contents rather than reading pixels back.
- `GPU_VECTORS.md`'s note that the software renderer has no render
  targets needs checking against the SDL version in use; the plan
  depends on it. `vid_read_texture` already falls back to the
  backbuffer when `SDL_RenderTargetSupported()` is false.
- What carries over to the segment ring: the lit-point arrays, the
  target texture and the capture hook. What does not: the per-tile
  rebuild from dense stamps.

## Plan

- [x] Measure lit pixels per active tile on the Imlac, PDP-1 and VT11,
      and the time `draw_tile()` and the upload take per frame (see
      Measurements; the VT11 was not re-run for the upload).
- [x] Split `draw_tile()` into aging (stamps to a lit-point list) and
      the CPU rasterizer sink: `tile_collect()`, `tile_age()` and
      `tile_paint()` in `display.c`, with tests on the list. The list
      stores tile-local `uint16_t` positions and stamps (not
      `SDL_Point`), so `display.c` stays free of SDL; the backend
      converts them. Measured (same timers as
      above, uncommitted): `display_frame()` on the PDP-1 went from 80
      to 100 us to 42 to 62 us; on the Imlac at about 357 active tiles,
      from 690 to 830 us to 410 to 500 us.
- [x] Add the point plotter sink and its color buckets: `tile_bucket()`
      and `tile_plot()` in `display.c` (a counting sort by color key,
      one run per color), and `ws_can_plot()` and `ws_plot()` in
      `ws.h`. `display.c` asks `ws_can_plot()` once after `ws_init()`.
      `sim_ws.c` passes `ws_plot()` on to `vid_plot_window()`, and
      `ws_can_plot()` says whether the window got a GPU frame (next
      item). Tests check the runs and that a plotted frame equals a
      drawn one.
- [x] Add the render-target window mode to `sim_video.c`
      (`SIM_VID_GPU_FRAME`): the window's texture is a
      `SDL_TEXTUREACCESS_TARGET` one if the renderer has them, drawn
      only by `vid_plot_window()` (fill the tile black, then one
      `SDL_RenderDrawPoints` per run), presented with no upload, read
      by screenshots, and flagged by `vid_take_target_lost()` after
      `SDL_RENDER_TARGETS_RESET` or `SDL_RENDER_DEVICE_RESET`, which
      makes `sim_ws.c` call `display_repaint()`. The frame callback
      selects the target once per frame so SDL batches the plots. On a
      window with a frame buffer `vid_plot_window()` builds the tile's
      pixels and draws them, so it is right everywhere. Tests run on the
      dummy driver's software renderer.
      **Off by default:** `sim_ws.c` asks for it only when
      `ZIMH_DISPLAY_GPU` is set to something other than empty or `0`.
- [x] Check the GPU frame on real renderers here (Direct3D 9 and 11):
      PDP-1 screenshots match the CPU path by eye; the Imlac looks right
      on both with only the minor flicker expected of the hardware.
      Whole-process CPU shows no win, and none was the goal: the mode is
      groundwork for GPU line drawing that replaces Bresenham in
      `display.c`, not a CPU optimization. Off by default until that
      work uses it.
- [ ] Still unchecked: Metal and OpenGL, a pixel-exact comparison of
      point rasterization across renderers, and recovery from a real
      device reset.
- [ ] Choose the density threshold from the measurements.
- [ ] Write the segment ring buffer and its tests.
- [ ] Prototype the GPU renderer for the Imlac (P31, one component) and
      compare the screen with the CPU path at 100% and 96%.
- [ ] Add the fresh layer and confirm, with screen captures, that SSV
      does not pulse.
- [ ] Add the VT11 (P31) and the PDP-1 Type 30 (P7, two components).
- [ ] Decide what to do about the brighten rule.
- [ ] Pick the renderer when the window opens; keep the CPU path as the
      fallback and for tests.
