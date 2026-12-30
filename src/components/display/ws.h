/*
 * Interface between display.c and its window-system backend
 */

/*
 * Copyright (c) 2003-2004, Philip L. Budne
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * Except as contained in this notice, the names of the authors shall
 * not be used in advertising or otherwise to promote the sale, use or
 * other dealings in this Software without prior written authorization
 * from the authors.
 */

/*
 * display.c draws through these calls and nothing else, so its unit
 * tests replace them with a recording fake. The one real backend is
 * sim_ws.c, on top of sim_video. Unless you are writing a backend or a
 * fake, you should not be looking here!
 */

#ifndef WS_H
#define WS_H

#include <stdbool.h>
#include <stdint.h>

struct DEVICE;

/* Open an xp by yp pixel window titled name, cleared to black; true on
   success. */
bool ws_init(const char *name, int xp, int yp, struct DEVICE *dptr);
void ws_shutdown(void);

/*
 * Map a color with 16-bit components to the backend's pixel value.
 * display.c stores the pixel and hands it back to ws_draw().
 */
uint32_t ws_color_rgb(int r, int g, int b);

/*
 * Run fn(arg) every period_ms milliseconds on the window system's
 * thread (the SDL thread), not the simulator's, while the window is
 * open. A NULL fn removes it; once that returns, fn is not running and
 * will not run again. True on success.
 */
typedef void (*ws_frame_fn)(void *arg);
bool ws_set_frame_callback(int period_ms, ws_frame_fn fn, void *arg);

/*
 * From the frame callback only: paint a w by h block of pixels, rows
 * top to bottom, at (x, y) in window coordinates (0,0 is the TOP left).
 * What is painted is shown without further calls.
 */
void ws_draw(int x, int y, int w, int h, const uint32_t *pixels);

/* n consecutive entries of a ws_tile_plot's pos[], all in one pixel value. */
struct ws_run {
    uint32_t pixel;
    int n;
};

/*
 * One tile to repaint by plotting its lit points instead of sending all
 * of its pixels: clear the w by h tile at (x, y) (window coordinates,
 * 0,0 the TOP left) to black, then set each point to its run's pixel.
 * A point is a tile-local position, (row << pos_shift) | column, always
 * inside the w by h tile. The runs' counts add up to the length of pos;
 * nruns may be 0, which just clears the tile. Both arrays are valid only
 * during the call.
 */
struct ws_tile_plot {
    int x, y, w, h;
    uint32_t black;
    int pos_shift;
    int nruns;
    const struct ws_run *runs;
    const uint16_t *pos;
};

/*
 * True if the backend can plot tiles with ws_plot(), which it should
 * only say if that is cheaper than ws_draw(). display.c asks once, after
 * ws_init(), and uses one call or the other for the life of the window.
 */
bool ws_can_plot(void);

/* From the frame callback only, like ws_draw(): repaint one tile. */
void ws_plot(const struct ws_tile_plot *tp);

/* Collect mouse and keyboard input, first sleeping maxus microseconds
   if that is a millisecond or more. */
void ws_poll(int maxus);

void ws_beep(void);

/* entries into display.c from below: */
void display_keyup(int);
void display_keydown(int);
void display_repaint(void);

/*
 * Globals set by O/S display level to SCALED location in display
 * coordinate system in order to save an upcall on every mouse
 * movement.
 *
 * *NOT* for consumption by clients of display.c; although display
 * clients can now get the scaling factor, real displays only give you
 * a light pen "hit" when the beam passes under the light pen.
 */

extern int ws_lp_x, ws_lp_y;

/* Microseconds since the previous call; ~0 on the first call. */
unsigned long os_elapsed(void);

#endif /* WS_H */
