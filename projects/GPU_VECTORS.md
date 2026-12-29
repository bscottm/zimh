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
6. **Renderer support.** Render targets and the maximum blend work on
   Direct3D 11, Metal and OpenGL. Check each, and fall back to the CPU
   path when `SDL_ComposeCustomBlendMode()` is not supported.
7. **Per simulator.** Point-only displays (PDP-1 Type 30, TX-0) gain
   sharp scaling but no speed. VT11 text is strokes and gains both.
   Check every `display_*` user: the simulators that call
   `display_init()` (`pdp1_dpy.c`, `pdp8_dpy.c`, `tx0_dpy.c`,
   `imlac_crt.c`, `linc_crt.c`, `tt2500_crt.c`, `ka10_iii.c`) and the
   display components (`vt11.c`, `type340.c`, `iii.c`, `ng.c`).

## Plan

- [ ] Write the segment ring buffer and its tests.
- [ ] Prototype the GPU renderer for the Imlac (P31, one component) and
      compare the screen with the CPU path at 100% and 96%.
- [ ] Add the fresh layer and confirm, with screen captures, that SSV
      does not pulse.
- [ ] Add the VT11 (P31) and the PDP-1 Type 30 (P7, two components).
- [ ] Decide what to do about the brighten rule.
- [ ] Pick the renderer when the window opens; keep the CPU path as the
      fallback and for tests.
